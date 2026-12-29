#include "AudioNativeApi.h"
#include "AudioDsp.h"
#include "CaauFormat.h"
#include "miniaudio.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
#include <xmmintrin.h>
#define CA_AUDIO_HAS_SSE 1
#else
#define CA_AUDIO_HAS_SSE 0
#endif

namespace cascaded::audio {

namespace {

constexpr uint32_t kMaxBlockFrames = 1024;
constexpr uint32_t kMaxClips = 256;
constexpr uint32_t kMaxPhysicalVoices = 128;
constexpr uint32_t kMaxVirtualVoices = 128;
constexpr uint32_t kMaxStreams = 16;
constexpr size_t kCommandQueueCapacity = 1024;
constexpr size_t kStreamRingSamples = 32768; // 16384 stereo float samples (~341ms @ 48kHz)

void CopyError(char* buf, int32_t cap, const std::string& msg) {
    if (!buf || cap <= 0) return;
    size_t n = std::min(msg.size(), static_cast<size_t>(cap - 1));
    std::memcpy(buf, msg.data(), n);
    buf[n] = '\0';
}

struct ScopedFtzDaz {
#if CA_AUDIO_HAS_SSE
    unsigned int prevCsr;
    ScopedFtzDaz() noexcept : prevCsr(_mm_getcsr()) {
        _mm_setcsr(prevCsr | 0x8040u); // FTZ (0x8000) | DAZ (0x0040)
    }
    ~ScopedFtzDaz() noexcept {
        _mm_setcsr(prevCsr);
    }
#endif
};

uint8_t DetectSourceEncoding(const std::string& path, const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "RIFF", 4) == 0 && std::memcmp(bytes.data() + 8, "WAVE", 4) == 0)
        return CA_AUDIO_ENC_WAV;
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0)
        return CA_AUDIO_ENC_OGG;
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "fLaC", 4) == 0)
        return CA_AUDIO_ENC_FLAC;
    if (bytes.size() >= 3 && std::memcmp(bytes.data(), "ID3", 3) == 0)
        return CA_AUDIO_ENC_MP3;
    if (bytes.size() >= 2 && bytes[0] == 0xFF && (bytes[1] & 0xE0) == 0xE0)
        return CA_AUDIO_ENC_MP3;

    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".wav") return CA_AUDIO_ENC_WAV;
    if (ext == ".ogg") return CA_AUDIO_ENC_OGG;
    if (ext == ".flac") return CA_AUDIO_ENC_FLAC;
    if (ext == ".mp3") return CA_AUDIO_ENC_MP3;
    return CA_AUDIO_ENC_WAV;
}

bool WriteFileAtomic(const std::string& dstPath, const uint8_t* header, const uint8_t* payload, size_t payloadBytes, std::string& err) {
    try {
        std::filesystem::path target = std::filesystem::u8path(dstPath);
        if (target.has_parent_path()) {
            std::filesystem::create_directories(target.parent_path());
        }
        std::filesystem::path tmp = target;
        tmp += ".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                err = "Failed to open temp output file: " + tmp.string();
                return false;
            }
            ofs.write(reinterpret_cast<const char*>(header), kCaauHeaderSize);
            if (payloadBytes > 0) {
                ofs.write(reinterpret_cast<const char*>(payload), static_cast<std::streamsize>(payloadBytes));
            }
            if (!ofs.good()) {
                err = "Failed writing CAAU bytes to: " + tmp.string();
                return false;
            }
        }
        std::error_code ec;
        std::filesystem::rename(tmp, target, ec);
        if (ec) {
            std::filesystem::remove(target, ec);
            ec.clear();
            std::filesystem::rename(tmp, target, ec);
            if (ec) {
                std::filesystem::remove(tmp, ec);
                err = "Failed atomically replacing destination: " + dstPath;
                return false;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        err = ex.what();
        return false;
    }
}

enum class CmdKind : uint8_t {
    Play = 1,
    StopVoice = 2,
    StopAll = 3,
    SetPaused = 4,
    SetVoiceTransform = 5,
    SetVoiceGainPitch = 6,
    SetBusParams = 7,
    SetDucking = 8,
    UnloadClip = 9
};

struct MixerCommand {
    CmdKind kind{};
    uint32_t handle = 0;
    uint32_t clipSlot = 0;
    int32_t streamSlot = -1;
    int32_t i0 = 0;
    int32_t i1 = 0;
    int32_t i2 = 0;
    int32_t i3 = 0;
    float f0 = 0.0f;
    float f1 = 0.0f;
    float f2 = 0.0f;
    float f3 = 0.0f;
    float f4 = 0.0f;
    float f5 = 0.0f;
    float f6 = 0.0f;
    float f7 = 0.0f;
};

enum class ClipState : uint32_t {
    Free = 0,
    Ready = 1,
    Unloading = 2,
    UnloadingRtDone = 3
};

struct ClipSlot {
    std::atomic<uint32_t> state{static_cast<uint32_t>(ClipState::Free)};
    uint32_t clipId = 0;
    uint32_t sampleRate = 48000;
    uint16_t channels = 1;
    uint8_t loadMode = CA_AUDIO_LOAD_PRELOAD;
    uint8_t encoding = CA_AUDIO_ENC_PCM_F32;
    uint64_t totalFrames = 0;
    uint64_t loopStart = 0;
    uint64_t loopEnd = 0;
    std::vector<float> pcmFloat;     // Non-empty for Preload clips
    std::vector<uint8_t> encodedRaw; // Non-empty for Stream clips
};

struct StreamSlot {
    std::atomic<uint8_t> inUse{0};
    std::atomic<uint8_t> needOpen{0};
    std::atomic<uint8_t> needClose{0};
    std::atomic<uint8_t> eof{0};
    std::atomic<uint8_t> loop{0};
    std::atomic<uint32_t> voiceHandle{0};
    std::atomic<uint32_t> clipSlotIndex{0};
    SpscRing<float, kStreamRingSamples> ring;

    // Owned exclusively by background decode thread:
    ma_decoder decoder{};
    bool decoderOpen = false;
    uint32_t openVoiceHandle = 0;
    uint64_t decodedFrames = 0;
    uint64_t loopStart = 0;
    uint64_t loopEnd = 0;
    std::array<float, 1024> decodeScratch{};
};

struct VoiceSlot {
    bool active = false;
    bool stopping = false;
    bool loop = false;
    bool spatial = false;
    bool allowVirtualize = true;
    uint32_t handle = 0;
    uint32_t clipSlot = 0;
    int32_t streamSlot = -1;
    int32_t bus = CA_AUDIO_BUS_SFX;
    int32_t priority = 0;
    int32_t attenuation = CA_AUDIO_ATTEN_INVERSE;
    double cursorFrames = 0.0;
    float baseGain = 1.0f;
    float pitch = 1.0f;
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
    float minDistance = 1.0f;
    float maxDistance = 50.0f;
    float occlusion = 0.0f;
    float reverbSend = 0.0f;
    float lastStreamL = 0.0f;
    float lastStreamR = 0.0f;
    SmoothedFloat voiceGain;
    SmoothedFloat panGainL;
    SmoothedFloat panGainR;
    StereoBiquad occlusionFilter;
};

struct VirtualVoiceSlot {
    bool active = false;
    bool loop = false;
    bool spatial = false;
    uint32_t handle = 0;
    uint32_t clipSlot = 0;
    int32_t bus = CA_AUDIO_BUS_SFX;
    int32_t priority = 0;
    int32_t attenuation = CA_AUDIO_ATTEN_INVERSE;
    double cursorFrames = 0.0;
    float baseGain = 1.0f;
    float pitch = 1.0f;
    float posX = 0.0f, posY = 0.0f, posZ = 0.0f;
    float minDistance = 1.0f;
    float maxDistance = 50.0f;
    float occlusion = 0.0f;
    float reverbSend = 0.0f;
};

struct BusState {
    float targetGain = 1.0f;
    bool mute = false;
    bool solo = false;
    float reverbSend = 0.0f;
    int32_t filterType = CA_AUDIO_FILTER_NONE;
    float filterCutoffHz = 20000.0f;
    SmoothedFloat smoothGain;
    StereoBiquad filter;
};

} // namespace

} // namespace cascaded::audio

struct ca_audio_engine {
    uint32_t sampleRate = 48000;
    uint32_t maxVoices = 64;
    uint32_t maxVirtualVoices = 64;
    uint32_t rampSamples = 384; // ~8ms at 48kHz
    int32_t actualDeviceMode = CA_AUDIO_DEVICE_OFFLINE;

    // Device state (miniaudio)
    ma_device device{};
    bool deviceInitialized = false;

    // Lock-free command queue (Game -> RT)
    cascaded::audio::SpscRing<cascaded::audio::MixerCommand, cascaded::audio::kCommandQueueCapacity> cmdQueue;
    std::atomic<uint64_t> droppedCommands{0};
    std::atomic<uint32_t> nextClipId{1};
    std::atomic<uint32_t> nextVoiceHandle{1};

    // Seqlock-protected listener snapshot (Game -> RT: zero torn reads, strictly wait-free on RT)
    std::mutex listenerWriteMutex; // Non-RT writer serialization only; NEVER touched on RT thread!
    std::atomic<uint64_t> listenerSeq{0};
    ca_audio_listener_t listenerPublished{};
    ca_audio_listener_t listenerRtCached{};

    // Preallocated clip table
    std::mutex clipManageMutex; // Non-RT clip load/unload serialization only; NEVER touched on RT thread!
    std::atomic<uint32_t> pendingClipUnloads{0};
    std::array<cascaded::audio::ClipSlot, cascaded::audio::kMaxClips> clips;

    // Preallocated voice pools & DSP state (RT thread owned)
    std::array<cascaded::audio::VoiceSlot, cascaded::audio::kMaxPhysicalVoices> voices;
    std::array<cascaded::audio::VirtualVoiceSlot, cascaded::audio::kMaxVirtualVoices> virtualVoices;
    std::array<cascaded::audio::BusState, CA_AUDIO_BUS_COUNT> buses;
    cascaded::audio::FreeverbStereo reverb;
    cascaded::audio::StereoPannerSpatializer defaultSpatializer;
    const cascaded::audio::ISpatializer* spatializer = &defaultSpatializer;

    // Preallocated per-bus stereo block scratch buffers (zero RT alloc)
    std::array<std::array<float, cascaded::audio::kMaxBlockFrames>, CA_AUDIO_BUS_COUNT> busL{};
    std::array<std::array<float, cascaded::audio::kMaxBlockFrames>, CA_AUDIO_BUS_COUNT> busR{};

    // Pause smoothing & sidechain ducking
    bool paused = false;
    cascaded::audio::SmoothedFloat pauseGain;
    bool duckEnabled = true;
    float duckThreshold = 0.05f;
    float duckTargetGain = 0.35f;
    float duckAttackMs = 20.0f;
    float duckReleaseMs = 250.0f;
    float bgmDuckGain = 1.0f;

    // Streaming background decode thread + preallocated slots
    std::array<cascaded::audio::StreamSlot, cascaded::audio::kMaxStreams> streams;
    std::thread streamThread;
    std::mutex streamPumpMutex; // Non-RT only: serializes PumpStreamsOnce between streamThread and ca_audio_pump_streams; NEVER touched on RT thread!
    std::mutex streamWakeMutex;
    std::condition_variable streamWakeCv;
    std::atomic<bool> streamRunning{false};

    // Diagnostics (updated atomically by RT thread)
    std::atomic<uint32_t> statActiveVoices{0};
    std::atomic<uint32_t> statVirtualVoices{0};
    std::atomic<uint64_t> statStreamUnderruns{0};
    std::atomic<uint64_t> statRenderedFrames{0};
    std::atomic<float> statVoiceBusRms{0.0f};
    std::atomic<float> statBgmDuckGain{1.0f};

    // Cursor inspection snapshot (updated by RT thread for deterministic tests)
    static constexpr uint32_t kCursorCacheSize = 128;
    struct CursorSnapshot {
        std::atomic<uint32_t> handle{0};
        std::atomic<double> cursor{0.0};
        std::atomic<int32_t> isVirtual{0};
    };
    std::array<CursorSnapshot, kCursorCacheSize> cursorSnapshots;

    void InitializeState(const ca_audio_config_t& cfg, bool hasExplicitConfig) {
        sampleRate = (cfg.sample_rate >= 8000 && cfg.sample_rate <= 192000) ? cfg.sample_rate : 48000;
        maxVoices = std::clamp(cfg.max_voices == 0 ? 64u : cfg.max_voices, 1u, cascaded::audio::kMaxPhysicalVoices);
        uint32_t reqVirt = hasExplicitConfig ? cfg.max_virtual_voices : (cfg.max_virtual_voices == 0 ? 64u : cfg.max_virtual_voices);
        maxVirtualVoices = std::min(reqVirt, cascaded::audio::kMaxVirtualVoices);
        float rampMs = (cfg.ramp_ms >= 0.0f && cfg.ramp_ms <= 200.0f) ? cfg.ramp_ms : 8.0f;
        rampSamples = std::max(1u, static_cast<uint32_t>(std::round(rampMs * 0.001f * static_cast<float>(sampleRate))));

        ca_audio_listener_t defL{};
        defL.fwd_z = -1.0f;
        defL.up_y = 1.0f;
        listenerPublished = defL;
        listenerRtCached = defL;
        listenerSeq.store(0, std::memory_order_relaxed);

        for (int b = 0; b < CA_AUDIO_BUS_COUNT; ++b) {
            buses[b].targetGain = 1.0f;
            buses[b].mute = false;
            buses[b].solo = false;
            buses[b].reverbSend = 0.0f;
            buses[b].filterType = CA_AUDIO_FILTER_NONE;
            buses[b].filterCutoffHz = 20000.0f;
            buses[b].smoothGain.Snap(1.0f);
            buses[b].filter.ResetState();
        }
        reverb.Initialize(static_cast<float>(sampleRate));
        pauseGain.Snap(1.0f);
    }

    int32_t ReserveStreamSlot(uint32_t clipSlotIdx, uint32_t voiceHandle, bool loop) {
        std::lock_guard<std::mutex> pumpLock(streamPumpMutex);
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t i = 0; i < cascaded::audio::kMaxStreams; ++i) {
                if (streams[i].inUse.load(std::memory_order_acquire) == 0) {
                    streams[i].ring.Reset();
                    streams[i].eof.store(0, std::memory_order_relaxed);
                    streams[i].needClose.store(0, std::memory_order_relaxed);
                    streams[i].loop.store(loop ? 1 : 0, std::memory_order_relaxed);
                    streams[i].clipSlotIndex.store(clipSlotIdx, std::memory_order_relaxed);
                    streams[i].voiceHandle.store(voiceHandle, std::memory_order_relaxed);
                    streams[i].needOpen.store(1, std::memory_order_relaxed);
                    streams[i].inUse.store(1, std::memory_order_release);
                    WakeStreamThread();
                    return static_cast<int32_t>(i);
                }
            }
            if (pass == 0) {
                // Reclaim any slots marked needClose immediately before reporting exhaustion.
                PumpStreamsOnceLocked();
            }
        }
        return -1;
    }

    void ReleaseStreamSlotFromRt(int32_t streamIdx) noexcept {
        if (streamIdx < 0 || streamIdx >= static_cast<int32_t>(cascaded::audio::kMaxStreams)) return;
        streams[streamIdx].needClose.store(1, std::memory_order_release);
    }

    void WakeStreamThread() {
        streamWakeCv.notify_one();
    }

    void PumpStreamsOnce() {
        std::lock_guard<std::mutex> pumpLock(streamPumpMutex);
        PumpStreamsOnceLocked();
    }

    void PumpStreamsOnceLocked() {
        for (uint32_t i = 0; i < cascaded::audio::kMaxStreams; ++i) {
            auto& s = streams[i];
            if (s.inUse.load(std::memory_order_acquire) == 0) continue;

            if (s.needClose.load(std::memory_order_acquire) != 0) {
                if (s.decoderOpen) {
                    ma_decoder_uninit(&s.decoder);
                    s.decoderOpen = false;
                }
                s.ring.Reset();
                s.needOpen.store(0, std::memory_order_relaxed);
                s.needClose.store(0, std::memory_order_relaxed);
                s.eof.store(0, std::memory_order_relaxed);
                s.voiceHandle.store(0, std::memory_order_relaxed);
                s.inUse.store(0, std::memory_order_release);
                continue;
            }

            if (s.needOpen.load(std::memory_order_acquire) != 0) {
                if (s.decoderOpen) {
                    ma_decoder_uninit(&s.decoder);
                    s.decoderOpen = false;
                }
                uint32_t cIdx = s.clipSlotIndex.load(std::memory_order_acquire);
                if (cIdx < cascaded::audio::kMaxClips &&
                    clips[cIdx].state.load(std::memory_order_acquire) == static_cast<uint32_t>(cascaded::audio::ClipState::Ready) &&
                    !clips[cIdx].encodedRaw.empty()) {
                    ma_decoder_config decCfg = ma_decoder_config_init(ma_format_f32, 2, sampleRate);
                    if (ma_decoder_init_memory(clips[cIdx].encodedRaw.data(), clips[cIdx].encodedRaw.size(), &decCfg, &s.decoder) == MA_SUCCESS) {
                        s.decoderOpen = true;
                        s.openVoiceHandle = s.voiceHandle.load(std::memory_order_relaxed);
                        s.decodedFrames = 0;
                        double scale = (clips[cIdx].sampleRate > 0)
                            ? static_cast<double>(sampleRate) / static_cast<double>(clips[cIdx].sampleRate)
                            : 1.0;
                        s.loopStart = static_cast<uint64_t>(std::llround(static_cast<double>(clips[cIdx].loopStart) * scale));
                        s.loopEnd = (clips[cIdx].loopEnd > clips[cIdx].loopStart)
                            ? static_cast<uint64_t>(std::llround(static_cast<double>(clips[cIdx].loopEnd) * scale))
                            : 0;
                    } else {
                        s.eof.store(1, std::memory_order_release);
                    }
                } else {
                    s.eof.store(1, std::memory_order_release);
                }
                s.needOpen.store(0, std::memory_order_release);
            }

            if (!s.decoderOpen || s.eof.load(std::memory_order_relaxed) != 0) continue;

            // Fill lock-free ring buffer with stereo float32 chunks.
            while (s.ring.AvailableToWrite() >= 1024) {
                ma_uint64 toRead = 512;
                bool hitLoopEnd = false;
                if (s.loopEnd > s.loopStart && s.decodedFrames < s.loopEnd) {
                    ma_uint64 rem = s.loopEnd - s.decodedFrames;
                    if (rem <= toRead) {
                        toRead = rem;
                        hitLoopEnd = true;
                    }
                } else if (s.loopEnd > s.loopStart && s.decodedFrames >= s.loopEnd) {
                    hitLoopEnd = true;
                    toRead = 0;
                }

                ma_uint64 framesRead = 0;
                ma_result r = MA_SUCCESS;
                if (toRead > 0) {
                    r = ma_decoder_read_pcm_frames(&s.decoder, s.decodeScratch.data(), toRead, &framesRead);
                    if (framesRead > 0) {
                        for (ma_uint64 f = 0; f < framesRead; ++f) {
                            s.ring.TryPush(s.decodeScratch[f * 2 + 0]);
                            s.ring.TryPush(s.decodeScratch[f * 2 + 1]);
                        }
                        s.decodedFrames += framesRead;
                    }
                }
                if (hitLoopEnd || r != MA_SUCCESS || framesRead < toRead) {
                    if (s.loop.load(std::memory_order_relaxed) != 0) {
                        ma_decoder_seek_to_pcm_frame(&s.decoder, s.loopStart);
                        s.decodedFrames = s.loopStart;
                        if (framesRead == 0 && !hitLoopEnd) break;
                    } else {
                        s.eof.store(1, std::memory_order_release);
                        break;
                    }
                }
            }
        }

        // Reclaim any Stream clips that RT has finished unloading once no active StreamSlot references them.
        for (uint32_t c = 0; c < cascaded::audio::kMaxClips; ++c) {
            if (clips[c].state.load(std::memory_order_acquire) != static_cast<uint32_t>(cascaded::audio::ClipState::UnloadingRtDone))
                continue;
            bool referenced = false;
            for (uint32_t i = 0; i < cascaded::audio::kMaxStreams; ++i) {
                if (streams[i].inUse.load(std::memory_order_acquire) != 0 &&
                    streams[i].clipSlotIndex.load(std::memory_order_relaxed) == c) {
                    referenced = true;
                    break;
                }
            }
            if (!referenced) {
                clips[c].encodedRaw.clear();
                clips[c].pcmFloat.clear();
                clips[c].state.store(static_cast<uint32_t>(cascaded::audio::ClipState::Free), std::memory_order_release);
            }
        }
    }

    void StreamThreadLoop() {
        while (streamRunning.load(std::memory_order_acquire)) {
            PumpStreamsOnce();
            std::unique_lock<std::mutex> lk(streamWakeMutex);
            streamWakeCv.wait_for(lk, std::chrono::milliseconds(4));
        }
        // Clean up any remaining open decoders before thread exits.
        for (uint32_t i = 0; i < cascaded::audio::kMaxStreams; ++i) {
            if (streams[i].decoderOpen) {
                ma_decoder_uninit(&streams[i].decoder);
                streams[i].decoderOpen = false;
            }
        }
    }

    bool PushCommand(const cascaded::audio::MixerCommand& cmd) noexcept {
        if (!cmdQueue.TryPush(cmd)) {
            droppedCommands.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }

    ca_audio_listener_t ReadListenerRt() noexcept {
        for (int attempt = 0; attempt < 4; ++attempt) {
            uint64_t s1 = listenerSeq.load(std::memory_order_acquire);
            if ((s1 & 1u) != 0) continue;
            ca_audio_listener_t snap = listenerPublished;
            std::atomic_thread_fence(std::memory_order_acquire);
            uint64_t s2 = listenerSeq.load(std::memory_order_relaxed);
            if (s1 == s2) {
                listenerRtCached = snap;
                return snap;
            }
        }
        return listenerRtCached;
    }

    void ProcessClipUnloadRt(uint32_t clipSlot) noexcept {
        using namespace cascaded::audio;
        if (clipSlot >= kMaxClips) return;
        if (clips[clipSlot].state.load(std::memory_order_acquire) != static_cast<uint32_t>(ClipState::Unloading))
            return;
        for (uint32_t i = 0; i < maxVoices; ++i) {
            if (voices[i].active && voices[i].clipSlot == clipSlot) {
                ReleaseVoice(voices[i]);
            }
        }
        for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
            if (virtualVoices[i].active && virtualVoices[i].clipSlot == clipSlot) {
                virtualVoices[i].active = false;
                virtualVoices[i].handle = 0;
            }
        }
        if (clips[clipSlot].loadMode == CA_AUDIO_LOAD_PRELOAD) {
            clips[clipSlot].state.store(static_cast<uint32_t>(ClipState::Free), std::memory_order_release);
        } else {
            clips[clipSlot].state.store(static_cast<uint32_t>(ClipState::UnloadingRtDone), std::memory_order_release);
        }
        uint32_t prev = pendingClipUnloads.load(std::memory_order_relaxed);
        while (prev > 0 && !pendingClipUnloads.compare_exchange_weak(prev, prev - 1, std::memory_order_release, std::memory_order_relaxed)) {}
    }

    // ---- Real-Time Audio Thread Path (STRICT: ZERO LOCKS, ZERO ALLOCS, ZERO IO) ----

    void ReleaseVoice(cascaded::audio::VoiceSlot& v) noexcept {
        if (v.streamSlot >= 0) {
            ReleaseStreamSlotFromRt(v.streamSlot);
            v.streamSlot = -1;
        }
        v.active = false;
        v.stopping = false;
        v.handle = 0;
    }

    bool DemoteToVirtual(const cascaded::audio::VoiceSlot& v) noexcept {
        if (!v.allowVirtualize || maxVirtualVoices == 0 || v.streamSlot >= 0) return false;
        for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
            if (!virtualVoices[i].active) {
                auto& vv = virtualVoices[i];
                vv.active = true;
                vv.loop = v.loop;
                vv.spatial = v.spatial;
                vv.handle = v.handle;
                vv.clipSlot = v.clipSlot;
                vv.bus = v.bus;
                vv.priority = v.priority;
                vv.attenuation = v.attenuation;
                vv.cursorFrames = v.cursorFrames;
                vv.baseGain = v.baseGain;
                vv.pitch = v.pitch;
                vv.posX = v.posX; vv.posY = v.posY; vv.posZ = v.posZ;
                vv.minDistance = v.minDistance;
                vv.maxDistance = v.maxDistance;
                vv.occlusion = v.occlusion;
                vv.reverbSend = v.reverbSend;
                return true;
            }
        }
        return false;
    }

    int32_t AllocateVoiceSlot(int32_t newPriority, float newGain) noexcept {
        for (uint32_t i = 0; i < maxVoices; ++i) {
            if (!voices[i].active) return static_cast<int32_t>(i);
        }
        // Voice stealing: pick lowest (priority, effectiveGain), preferring stopping voices first.
        int32_t victim = -1;
        for (uint32_t i = 0; i < maxVoices; ++i) {
            if (voices[i].stopping) {
                victim = static_cast<int32_t>(i);
                break;
            }
        }
        if (victim < 0) {
            int32_t worstPri = newPriority;
            float worstGain = newGain;
            for (uint32_t i = 0; i < maxVoices; ++i) {
                float eff = voices[i].baseGain * std::max(voices[i].panGainL.current, voices[i].panGainR.current);
                if (voices[i].priority < worstPri || (voices[i].priority == worstPri && eff < worstGain)) {
                    worstPri = voices[i].priority;
                    worstGain = eff;
                    victim = static_cast<int32_t>(i);
                }
            }
        }
        if (victim >= 0) {
            if (!voices[victim].stopping) {
                DemoteToVirtual(voices[victim]);
            }
            ReleaseVoice(voices[victim]);
        }
        return victim;
    }

    void ApplyCommandRt(const cascaded::audio::MixerCommand& cmd, const ca_audio_listener_t& listener) noexcept {
        using namespace cascaded::audio;
        switch (cmd.kind) {
            case CmdKind::Play: {
                if (cmd.clipSlot >= kMaxClips ||
                    clips[cmd.clipSlot].state.load(std::memory_order_acquire) != static_cast<uint32_t>(ClipState::Ready)) {
                    if (cmd.streamSlot >= 0) ReleaseStreamSlotFromRt(cmd.streamSlot);
                    return;
                }
                float gain = std::max(0.0f, SanitizeFinite(cmd.f0, 1.0f));
                float pitch = std::clamp(SanitizeFinite(cmd.f1, 1.0f), 0.1f, 4.0f);
                bool spatial = (cmd.i2 & 2) != 0;
                bool loop = (cmd.i2 & 1) != 0;
                bool allowVirt = (cmd.i2 & 4) != 0;

                // If 3D and already beyond maxDistance, go straight to virtual slot if allowed.
                SpatialOutput sp{};
                if (spatial) {
                    sp = spatializer->Evaluate(listener, cmd.f2, cmd.f3, cmd.f4, cmd.f5, cmd.f6, cmd.i3, cmd.f7);
                    if (sp.beyondMaxDistance && allowVirt && cmd.streamSlot < 0) {
                        for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
                            if (!virtualVoices[i].active) {
                                auto& vv = virtualVoices[i];
                                vv.active = true;
                                vv.loop = loop;
                                vv.spatial = true;
                                vv.handle = cmd.handle;
                                vv.clipSlot = cmd.clipSlot;
                                vv.bus = std::clamp(cmd.i0, static_cast<int32_t>(CA_AUDIO_BUS_BGM), static_cast<int32_t>(CA_AUDIO_BUS_VOICE));
                                vv.priority = cmd.i1;
                                vv.attenuation = cmd.i3;
                                vv.cursorFrames = 0.0;
                                vv.baseGain = gain;
                                vv.pitch = pitch;
                                vv.posX = cmd.f2; vv.posY = cmd.f3; vv.posZ = cmd.f4;
                                vv.minDistance = cmd.f5; vv.maxDistance = cmd.f6;
                                vv.occlusion = cmd.f7;
                                vv.reverbSend = 0.0f;
                                return;
                            }
                        }
                        return;
                    }
                }

                int32_t slot = AllocateVoiceSlot(cmd.i1, gain);
                if (slot < 0) {
                    if (cmd.streamSlot >= 0) ReleaseStreamSlotFromRt(cmd.streamSlot);
                    return;
                }
                auto& v = voices[slot];
                v.active = true;
                v.stopping = false;
                v.loop = loop;
                v.spatial = spatial;
                v.allowVirtualize = allowVirt;
                v.handle = cmd.handle;
                v.clipSlot = cmd.clipSlot;
                v.streamSlot = cmd.streamSlot;
                v.bus = std::clamp(cmd.i0, static_cast<int32_t>(CA_AUDIO_BUS_BGM), static_cast<int32_t>(CA_AUDIO_BUS_VOICE));
                v.priority = cmd.i1;
                v.attenuation = cmd.i3;
                v.cursorFrames = 0.0;
                v.baseGain = gain;
                v.pitch = pitch;
                v.posX = cmd.f2; v.posY = cmd.f3; v.posZ = cmd.f4;
                v.minDistance = std::max(0.05f, SanitizeFinite(cmd.f5, 1.0f));
                v.maxDistance = std::max(v.minDistance + 0.05f, SanitizeFinite(cmd.f6, 50.0f));
                v.occlusion = std::clamp(SanitizeFinite(cmd.f7, 0.0f), 0.0f, 1.0f);
                v.reverbSend = std::clamp(static_cast<float>((cmd.i2 >> 8) & 0xFF) / 255.0f, 0.0f, 1.0f);
                v.lastStreamL = 0.0f;
                v.lastStreamR = 0.0f;

                // Smooth fade-in from 0 to eliminate onset clicks.
                v.voiceGain.Snap(0.0f);
                v.voiceGain.SetTarget(gain, std::min(rampSamples, 64u));
                if (spatial) {
                    v.panGainL.Snap(sp.leftGain);
                    v.panGainR.Snap(sp.rightGain);
                } else {
                    v.panGainL.Snap(1.0f);
                    v.panGainR.Snap(1.0f);
                }
                v.occlusionFilter.ResetState();
                break;
            }
            case CmdKind::StopVoice: {
                for (uint32_t i = 0; i < maxVoices; ++i) {
                    if (voices[i].active && voices[i].handle == cmd.handle) {
                        voices[i].stopping = true;
                        voices[i].voiceGain.SetTarget(0.0f, rampSamples);
                    }
                }
                for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
                    if (virtualVoices[i].active && virtualVoices[i].handle == cmd.handle) {
                        virtualVoices[i].active = false;
                        virtualVoices[i].handle = 0;
                    }
                }
                break;
            }
            case CmdKind::StopAll: {
                for (uint32_t i = 0; i < maxVoices; ++i) {
                    if (voices[i].active) {
                        voices[i].stopping = true;
                        voices[i].voiceGain.SetTarget(0.0f, rampSamples);
                    }
                }
                for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
                    virtualVoices[i].active = false;
                    virtualVoices[i].handle = 0;
                }
                break;
            }
            case CmdKind::SetPaused: {
                paused = (cmd.i0 != 0);
                pauseGain.SetTarget(paused ? 0.0f : 1.0f, rampSamples);
                break;
            }
            case CmdKind::SetVoiceTransform: {
                for (uint32_t i = 0; i < maxVoices; ++i) {
                    if (voices[i].active && voices[i].handle == cmd.handle) {
                        voices[i].posX = SanitizeFinite(cmd.f0, voices[i].posX);
                        voices[i].posY = SanitizeFinite(cmd.f1, voices[i].posY);
                        voices[i].posZ = SanitizeFinite(cmd.f2, voices[i].posZ);
                        voices[i].occlusion = std::clamp(SanitizeFinite(cmd.f3, voices[i].occlusion), 0.0f, 1.0f);
                    }
                }
                for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
                    if (virtualVoices[i].active && virtualVoices[i].handle == cmd.handle) {
                        virtualVoices[i].posX = SanitizeFinite(cmd.f0, virtualVoices[i].posX);
                        virtualVoices[i].posY = SanitizeFinite(cmd.f1, virtualVoices[i].posY);
                        virtualVoices[i].posZ = SanitizeFinite(cmd.f2, virtualVoices[i].posZ);
                        virtualVoices[i].occlusion = std::clamp(SanitizeFinite(cmd.f3, virtualVoices[i].occlusion), 0.0f, 1.0f);
                    }
                }
                break;
            }
            case CmdKind::SetVoiceGainPitch: {
                float newGain = std::max(0.0f, SanitizeFinite(cmd.f0, 1.0f));
                float newPitch = std::clamp(SanitizeFinite(cmd.f1, 1.0f), 0.1f, 4.0f);
                for (uint32_t i = 0; i < maxVoices; ++i) {
                    if (voices[i].active && voices[i].handle == cmd.handle && !voices[i].stopping) {
                        voices[i].baseGain = newGain;
                        voices[i].pitch = newPitch;
                        voices[i].voiceGain.SetTarget(newGain, rampSamples);
                    }
                }
                for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
                    if (virtualVoices[i].active && virtualVoices[i].handle == cmd.handle) {
                        virtualVoices[i].baseGain = newGain;
                        virtualVoices[i].pitch = newPitch;
                    }
                }
                break;
            }
            case CmdKind::SetBusParams: {
                if (cmd.i0 >= 0 && cmd.i0 < CA_AUDIO_BUS_COUNT) {
                    auto& b = buses[cmd.i0];
                    b.targetGain = std::max(0.0f, SanitizeFinite(cmd.f0, 1.0f));
                    b.mute = (cmd.i1 != 0);
                    b.solo = (cmd.i2 != 0);
                    b.filterType = std::clamp(cmd.i3, static_cast<int32_t>(CA_AUDIO_FILTER_NONE), static_cast<int32_t>(CA_AUDIO_FILTER_HIGHPASS));
                    b.filterCutoffHz = std::clamp(SanitizeFinite(cmd.f1, 20000.0f), 40.0f, static_cast<float>(sampleRate) * 0.45f);
                    b.reverbSend = std::clamp(SanitizeFinite(cmd.f2, 0.0f), 0.0f, 1.0f);
                    b.filter.Configure(b.filterType, b.filterCutoffHz, static_cast<float>(sampleRate));
                }
                break;
            }
            case CmdKind::SetDucking: {
                duckEnabled = (cmd.i0 != 0);
                duckThreshold = std::clamp(SanitizeFinite(cmd.f0, 0.05f), 0.001f, 1.0f);
                duckTargetGain = std::clamp(SanitizeFinite(cmd.f1, 0.35f), 0.0f, 1.0f);
                duckAttackMs = std::clamp(SanitizeFinite(cmd.f2, 20.0f), 1.0f, 2000.0f);
                duckReleaseMs = std::clamp(SanitizeFinite(cmd.f3, 250.0f), 5.0f, 5000.0f);
                break;
            }
            case CmdKind::UnloadClip: {
                ProcessClipUnloadRt(cmd.clipSlot);
                break;
            }
        }
    }

    void UpdateVirtualVoicesRt(uint32_t blockFrames, const ca_audio_listener_t& listener) noexcept {
        using namespace cascaded::audio;
        // Advance virtual voice cursors (zero DSP/mixing cost) and promote if audible and slot available.
        for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
            auto& vv = virtualVoices[i];
            if (!vv.active) continue;
            const auto& clip = clips[vv.clipSlot];
            if (clip.state.load(std::memory_order_acquire) != static_cast<uint32_t>(ClipState::Ready) || clip.totalFrames == 0) {
                vv.active = false;
                continue;
            }

            if (!paused || !pauseGain.IsSettled()) {
                double rateRatio = static_cast<double>(clip.sampleRate) / static_cast<double>(sampleRate);
                vv.cursorFrames += static_cast<double>(blockFrames) * static_cast<double>(vv.pitch) * rateRatio;
                uint64_t loopEnd = (clip.loopEnd > clip.loopStart && clip.loopEnd <= clip.totalFrames) ? clip.loopEnd : clip.totalFrames;
                if (vv.cursorFrames >= static_cast<double>(loopEnd)) {
                    if (vv.loop && loopEnd > clip.loopStart) {
                        double loopLen = static_cast<double>(loopEnd - clip.loopStart);
                        vv.cursorFrames = static_cast<double>(clip.loopStart) + std::fmod(vv.cursorFrames - static_cast<double>(clip.loopStart), loopLen);
                    } else {
                        vv.active = false;
                        continue;
                    }
                }
            }

            SpatialOutput sp{};
            bool audible = true;
            if (vv.spatial) {
                sp = spatializer->Evaluate(listener, vv.posX, vv.posY, vv.posZ, vv.minDistance, vv.maxDistance, vv.attenuation, vv.occlusion);
                audible = !sp.beyondMaxDistance;
            }
            if (audible) {
                // Check if any physical voice slot is free.
                for (uint32_t p = 0; p < maxVoices; ++p) {
                    if (!voices[p].active) {
                        auto& v = voices[p];
                        v.active = true;
                        v.stopping = false;
                        v.loop = vv.loop;
                        v.spatial = vv.spatial;
                        v.allowVirtualize = true;
                        v.handle = vv.handle;
                        v.clipSlot = vv.clipSlot;
                        v.streamSlot = -1;
                        v.bus = vv.bus;
                        v.priority = vv.priority;
                        v.attenuation = vv.attenuation;
                        v.cursorFrames = vv.cursorFrames;
                        v.baseGain = vv.baseGain;
                        v.pitch = vv.pitch;
                        v.posX = vv.posX; v.posY = vv.posY; v.posZ = vv.posZ;
                        v.minDistance = vv.minDistance;
                        v.maxDistance = vv.maxDistance;
                        v.occlusion = vv.occlusion;
                        v.reverbSend = vv.reverbSend;
                        v.voiceGain.Snap(0.0f);
                        v.voiceGain.SetTarget(vv.baseGain, rampSamples);
                        v.panGainL.Snap(vv.spatial ? sp.leftGain : 1.0f);
                        v.panGainR.Snap(vv.spatial ? sp.rightGain : 1.0f);
                        v.occlusionFilter.ResetState();
                        vv.active = false;
                        break;
                    }
                }
            }
        }
    }

    void RenderBlockRt(float* outInterleaved, uint32_t frames) noexcept {
        using namespace cascaded::audio;
        ScopedFtzDaz ftz;

        const ca_audio_listener_t listener = ReadListenerRt();

        MixerCommand cmd{};
        while (cmdQueue.TryPop(cmd)) {
            ApplyCommandRt(cmd, listener);
        }

        // Guarantee clip unloads are never lost even when the SPSC command queue was saturated.
        if (pendingClipUnloads.load(std::memory_order_acquire) > 0) {
            for (uint32_t c = 0; c < kMaxClips; ++c) {
                if (clips[c].state.load(std::memory_order_acquire) == static_cast<uint32_t>(ClipState::Unloading)) {
                    ProcessClipUnloadRt(c);
                }
            }
        }

        for (int b = 0; b < CA_AUDIO_BUS_COUNT; ++b) {
            std::memset(busL[b].data(), 0, frames * sizeof(float));
            std::memset(busR[b].data(), 0, frames * sizeof(float));
        }

        // Compute bus solo state (buses 1..4)
        bool anySolo = false;
        for (int b = CA_AUDIO_BUS_BGM; b <= CA_AUDIO_BUS_VOICE; ++b) {
            if (buses[b].solo) { anySolo = true; break; }
        }
        for (int b = 0; b < CA_AUDIO_BUS_COUNT; ++b) {
            bool muted = buses[b].mute || (anySolo && b >= CA_AUDIO_BUS_BGM && b <= CA_AUDIO_BUS_VOICE && !buses[b].solo);
            float goal = muted ? 0.0f : buses[b].targetGain;
            if (std::fabs(buses[b].smoothGain.target - goal) > 1.0e-5f) {
                buses[b].smoothGain.SetTarget(goal, rampSamples);
            }
        }

        // If completely paused and ramp settled at 0, output clean silence without advancing voice cursors.
        if (paused && pauseGain.IsSettled() && pauseGain.current <= 1.0e-6f) {
            std::memset(outInterleaved, 0, frames * 2 * sizeof(float));
            statRenderedFrames.fetch_add(frames, std::memory_order_relaxed);
            PublishStatsRt();
            return;
        }

        UpdateVirtualVoicesRt(frames, listener);

        // Mix active physical voices into their target sub-buses + Reverb send bus.
        for (uint32_t i = 0; i < maxVoices; ++i) {
            auto& v = voices[i];
            if (!v.active) continue;
            const auto& clip = clips[v.clipSlot];
            if (clip.state.load(std::memory_order_acquire) != static_cast<uint32_t>(ClipState::Ready) || clip.totalFrames == 0) {
                ReleaseVoice(v);
                continue;
            }

            // Spatialization update
            if (v.spatial) {
                SpatialOutput sp = spatializer->Evaluate(
                    listener, v.posX, v.posY, v.posZ, v.minDistance, v.maxDistance, v.attenuation, v.occlusion);
                if (sp.beyondMaxDistance && !v.stopping && v.allowVirtualize && v.streamSlot < 0) {
                    if (DemoteToVirtual(v)) {
                        ReleaseVoice(v);
                        continue;
                    }
                }
                v.panGainL.SetTarget(sp.leftGain, rampSamples);
                v.panGainR.SetTarget(sp.rightGain, rampSamples);
                if (v.occlusion > 0.001f) {
                    v.occlusionFilter.Configure(CA_AUDIO_FILTER_LOWPASS, sp.lowpassCutoffHz, static_cast<float>(sampleRate));
                } else {
                    v.occlusionFilter.Configure(CA_AUDIO_FILTER_NONE, 20000.0f, static_cast<float>(sampleRate));
                }
            } else {
                v.panGainL.SetTarget(1.0f, rampSamples);
                v.panGainR.SetTarget(1.0f, rampSamples);
                if (v.occlusion > 0.001f) {
                    float cut = 20000.0f * std::pow(600.0f / 20000.0f, v.occlusion);
                    v.occlusionFilter.Configure(CA_AUDIO_FILTER_LOWPASS, cut, static_cast<float>(sampleRate));
                } else {
                    v.occlusionFilter.Configure(CA_AUDIO_FILTER_NONE, 20000.0f, static_cast<float>(sampleRate));
                }
            }

            float* dstL = busL[v.bus].data();
            float* dstR = busR[v.bus].data();
            float* revL = busL[CA_AUDIO_BUS_REVERB_RETURN].data();
            float* revR = busR[CA_AUDIO_BUS_REVERB_RETURN].data();
            // Post-fader / mute / solo-respecting reverb send: muted or non-soloed buses send 0 wet signal.
            float busPostFactor = buses[v.bus].smoothGain.current;
            float revSend = std::max(v.reverbSend, buses[v.bus].reverbSend) * busPostFactor;

            if (v.streamSlot >= 0) {
                // Streaming voice: consume stereo float32 from lock-free ring buffer.
                auto& s = streams[v.streamSlot];
                for (uint32_t n = 0; n < frames; ++n) {
                    float sL = 0.0f, sR = 0.0f;
                    if (s.ring.AvailableToRead() >= 2) {
                        s.ring.TryPop(sL);
                        s.ring.TryPop(sR);
                        v.lastStreamL = sL;
                        v.lastStreamR = sR;
                        v.cursorFrames += 1.0;
                    } else if (s.eof.load(std::memory_order_acquire) != 0) {
                        ReleaseVoice(v);
                        break;
                    } else {
                        // Soft exponential decay on transient stream underrun to suppress clicks.
                        v.lastStreamL *= 0.95f;
                        v.lastStreamR *= 0.95f;
                        sL = v.lastStreamL;
                        sR = v.lastStreamR;
                        statStreamUnderruns.fetch_add(1, std::memory_order_relaxed);
                    }
                    float g = v.voiceGain.Next();
                    float gL = v.panGainL.Next() * g;
                    float gR = v.panGainR.Next() * g;
                    sL = SanitizeFinite(sL) * gL;
                    sR = SanitizeFinite(sR) * gR;
                    v.occlusionFilter.ProcessSample(sL, sR);
                    dstL[n] += sL;
                    dstR[n] += sR;
                    if (revSend > 1.0e-4f) {
                        revL[n] += sL * revSend;
                        revR[n] += sR * revSend;
                    }
                    if (v.stopping && v.voiceGain.IsSettled() && v.voiceGain.current <= 1.0e-5f) {
                        ReleaseVoice(v);
                        break;
                    }
                }
            } else {
                // Preload PCM voice: linear interpolation resampling + loop region.
                const float* pcm = clip.pcmFloat.data();
                const uint64_t total = clip.totalFrames;
                const uint64_t loopStart = clip.loopStart;
                const uint64_t loopEnd = (clip.loopEnd > loopStart && clip.loopEnd <= total) ? clip.loopEnd : total;
                const double step = static_cast<double>(v.pitch) * (static_cast<double>(clip.sampleRate) / static_cast<double>(sampleRate));
                const uint16_t ch = clip.channels;

                for (uint32_t n = 0; n < frames; ++n) {
                    if (v.cursorFrames >= static_cast<double>(loopEnd)) {
                        if (v.loop && loopEnd > loopStart) {
                            double loopLen = static_cast<double>(loopEnd - loopStart);
                            v.cursorFrames = static_cast<double>(loopStart) + std::fmod(v.cursorFrames - static_cast<double>(loopStart), loopLen);
                        } else {
                            ReleaseVoice(v);
                            break;
                        }
                    }
                    uint64_t idx0 = static_cast<uint64_t>(v.cursorFrames);
                    if (idx0 >= total) idx0 = total - 1;
                    uint64_t idx1 = idx0 + 1;
                    if (idx1 >= loopEnd) idx1 = v.loop ? loopStart : idx0;
                    float frac = static_cast<float>(v.cursorFrames - static_cast<double>(idx0));

                    float sL = 0.0f, sR = 0.0f;
                    if (ch == 1) {
                        float m = pcm[idx0] + (pcm[idx1] - pcm[idx0]) * frac;
                        sL = m;
                        sR = m;
                    } else {
                        sL = pcm[idx0 * 2 + 0] + (pcm[idx1 * 2 + 0] - pcm[idx0 * 2 + 0]) * frac;
                        sR = pcm[idx0 * 2 + 1] + (pcm[idx1 * 2 + 1] - pcm[idx0 * 2 + 1]) * frac;
                    }
                    v.cursorFrames += step;

                    float g = v.voiceGain.Next();
                    float gL = v.panGainL.Next() * g;
                    float gR = v.panGainR.Next() * g;
                    sL = SanitizeFinite(sL) * gL;
                    sR = SanitizeFinite(sR) * gR;
                    v.occlusionFilter.ProcessSample(sL, sR);
                    dstL[n] += sL;
                    dstR[n] += sR;
                    if (revSend > 1.0e-4f) {
                        revL[n] += sL * revSend;
                        revR[n] += sR * revSend;
                    }
                    if (v.stopping && v.voiceGain.IsSettled() && v.voiceGain.current <= 1.0e-5f) {
                        ReleaseVoice(v);
                        break;
                    }
                }
            }
        }

        // Process ReverbReturn bus
        reverb.ProcessBlock(busL[CA_AUDIO_BUS_REVERB_RETURN].data(), busR[CA_AUDIO_BUS_REVERB_RETURN].data(), frames);

        // Apply per-bus Biquad + smoothGain for BGM, SFX, UI, Voice, ReverbReturn; compute Voice RMS for Ducking.
        double voiceSqSum = 0.0;
        for (int b = CA_AUDIO_BUS_BGM; b <= CA_AUDIO_BUS_REVERB_RETURN; ++b) {
            auto& bus = buses[b];
            for (uint32_t n = 0; n < frames; ++n) {
                float l = busL[b][n];
                float r = busR[b][n];
                bus.filter.ProcessSample(l, r);
                float g = bus.smoothGain.Next();
                l *= g;
                r *= g;
                busL[b][n] = l;
                busR[b][n] = r;
                if (b == CA_AUDIO_BUS_VOICE) {
                    voiceSqSum += static_cast<double>(l) * l + static_cast<double>(r) * r;
                }
            }
        }

        float voiceRms = static_cast<float>(std::sqrt(voiceSqSum / std::max(1.0, static_cast<double>(frames) * 2.0)));
        statVoiceBusRms.store(voiceRms, std::memory_order_relaxed);

        // Sidechain ducking: Voice RMS smoothly ducks BGM bus gain.
        float blockMs = (static_cast<float>(frames) / static_cast<float>(sampleRate)) * 1000.0f;
        float desiredDuck = (duckEnabled && voiceRms > duckThreshold) ? duckTargetGain : 1.0f;
        float coeffMs = (desiredDuck < bgmDuckGain) ? duckAttackMs : duckReleaseMs;
        float alpha = 1.0f - std::exp(-blockMs / std::max(1.0f, coeffMs));
        bgmDuckGain = bgmDuckGain + (desiredDuck - bgmDuckGain) * std::clamp(alpha, 0.0f, 1.0f);
        statBgmDuckGain.store(bgmDuckGain, std::memory_order_relaxed);

        // Sum into Master bus, apply Master Biquad, Master gain, pause ramp, and Master Soft Limiter.
        auto& master = buses[CA_AUDIO_BUS_MASTER];
        for (uint32_t n = 0; n < frames; ++n) {
            float l = busL[CA_AUDIO_BUS_BGM][n] * bgmDuckGain
                    + busL[CA_AUDIO_BUS_SFX][n]
                    + busL[CA_AUDIO_BUS_UI][n]
                    + busL[CA_AUDIO_BUS_VOICE][n]
                    + busL[CA_AUDIO_BUS_REVERB_RETURN][n];
            float r = busR[CA_AUDIO_BUS_BGM][n] * bgmDuckGain
                    + busR[CA_AUDIO_BUS_SFX][n]
                    + busR[CA_AUDIO_BUS_UI][n]
                    + busR[CA_AUDIO_BUS_VOICE][n]
                    + busR[CA_AUDIO_BUS_REVERB_RETURN][n];

            master.filter.ProcessSample(l, r);
            float mg = master.smoothGain.Next() * pauseGain.Next();
            outInterleaved[n * 2 + 0] = SoftLimit(l * mg);
            outInterleaved[n * 2 + 1] = SoftLimit(r * mg);
        }

        statRenderedFrames.fetch_add(frames, std::memory_order_relaxed);
        PublishStatsRt();
    }

    void PublishStatsRt() noexcept {
        uint32_t act = 0;
        uint32_t virt = 0;
        uint32_t snapIdx = 0;
        for (uint32_t i = 0; i < maxVoices; ++i) {
            if (voices[i].active) {
                ++act;
                if (snapIdx < kCursorCacheSize) {
                    cursorSnapshots[snapIdx].handle.store(voices[i].handle, std::memory_order_relaxed);
                    cursorSnapshots[snapIdx].cursor.store(voices[i].cursorFrames, std::memory_order_relaxed);
                    cursorSnapshots[snapIdx].isVirtual.store(0, std::memory_order_relaxed);
                    ++snapIdx;
                }
            }
        }
        for (uint32_t i = 0; i < maxVirtualVoices; ++i) {
            if (virtualVoices[i].active) {
                ++virt;
                if (snapIdx < kCursorCacheSize) {
                    cursorSnapshots[snapIdx].handle.store(virtualVoices[i].handle, std::memory_order_relaxed);
                    cursorSnapshots[snapIdx].cursor.store(virtualVoices[i].cursorFrames, std::memory_order_relaxed);
                    cursorSnapshots[snapIdx].isVirtual.store(1, std::memory_order_relaxed);
                    ++snapIdx;
                }
            }
        }
        for (; snapIdx < kCursorCacheSize; ++snapIdx) {
            cursorSnapshots[snapIdx].handle.store(0, std::memory_order_relaxed);
        }
        statActiveVoices.store(act, std::memory_order_relaxed);
        statVirtualVoices.store(virt, std::memory_order_relaxed);
    }
};

namespace {

void MiniaudioDataCallback(ma_device* device, void* pOutput, const void* /*pInput*/, ma_uint32 frameCount) {
    auto* engine = static_cast<ca_audio_engine*>(device->pUserData);
    auto* out = static_cast<float*>(pOutput);
    if (!engine || !out || frameCount == 0) return;

    uint32_t offset = 0;
    while (offset < frameCount) {
        uint32_t chunk = std::min(frameCount - offset, cascaded::audio::kMaxBlockFrames);
        engine->RenderBlockRt(out + offset * 2, chunk);
        offset += chunk;
    }
}

} // namespace

extern "C" {

CA_AUDIO_API ca_audio_engine_t* ca_audio_engine_create(const ca_audio_config_t* config) {
    try {
        ca_audio_config_t cfg{};
        bool hasExplicit = (config != nullptr);
        if (config) {
            cfg = *config;
        } else {
            cfg.sample_rate = 48000;
            cfg.max_voices = 64;
            cfg.max_virtual_voices = 64;
            cfg.device_mode = CA_AUDIO_DEVICE_REAL;
            cfg.ramp_ms = 8.0f;
        }

        auto engine = std::make_unique<ca_audio_engine>();
        engine->InitializeState(cfg, hasExplicit);

        engine->streamRunning.store(true, std::memory_order_release);
        engine->streamThread = std::thread([e = engine.get()]() { e->StreamThreadLoop(); });

        if (cfg.device_mode == CA_AUDIO_DEVICE_REAL) {
            ma_device_config devCfg = ma_device_config_init(ma_device_type_playback);
            devCfg.playback.format = ma_format_f32;
            devCfg.playback.channels = 2;
            devCfg.sampleRate = engine->sampleRate;
            devCfg.dataCallback = MiniaudioDataCallback;
            devCfg.pUserData = engine.get();
            if (ma_device_init(nullptr, &devCfg, &engine->device) == MA_SUCCESS) {
                if (ma_device_start(&engine->device) == MA_SUCCESS) {
                    engine->deviceInitialized = true;
                    engine->actualDeviceMode = CA_AUDIO_DEVICE_REAL;
                } else {
                    ma_device_uninit(&engine->device);
                    engine->actualDeviceMode = CA_AUDIO_DEVICE_NULL;
                }
            } else {
                // Graceful fallback when host has no physical audio output device.
                engine->actualDeviceMode = CA_AUDIO_DEVICE_NULL;
            }
        } else if (cfg.device_mode == CA_AUDIO_DEVICE_NULL) {
            engine->actualDeviceMode = CA_AUDIO_DEVICE_NULL;
        } else {
            engine->actualDeviceMode = CA_AUDIO_DEVICE_OFFLINE;
        }

        return engine.release();
    } catch (...) {
        return nullptr;
    }
}

CA_AUDIO_API void ca_audio_engine_destroy(ca_audio_engine_t* engine) {
    if (!engine) return;
    // Strict shutdown ordering: stop OS audio callback first -> stop & join decode thread -> free clips.
    if (engine->deviceInitialized) {
        ma_device_stop(&engine->device);
        ma_device_uninit(&engine->device);
        engine->deviceInitialized = false;
    }
    engine->streamRunning.store(false, std::memory_order_release);
    engine->WakeStreamThread();
    if (engine->streamThread.joinable()) {
        engine->streamThread.join();
    }
    delete engine;
}

CA_AUDIO_API int32_t ca_audio_import_to_caau(
    const char* src_path_utf8,
    const char* dst_path_utf8,
    int32_t load_mode,
    int32_t force_mono,
    uint32_t target_sample_rate,
    uint64_t loop_start_frame,
    uint64_t loop_end_frame,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::audio;
    try {
        if (!src_path_utf8 || !dst_path_utf8 || !src_path_utf8[0] || !dst_path_utf8[0]) {
            CopyError(err_buf, err_cap, "Source and destination paths must be non-empty");
            return 1;
        }

        std::string srcStr(src_path_utf8);
        std::string dstStr(dst_path_utf8);
        std::vector<uint8_t> rawBytes;
        {
            std::ifstream ifs(std::filesystem::u8path(srcStr), std::ios::binary | std::ios::ate);
            if (!ifs) {
                CopyError(err_buf, err_cap, "Cannot open source audio file: " + srcStr);
                return 2;
            }
            auto sz = ifs.tellg();
            if (sz <= 0 || static_cast<uint64_t>(sz) > kMaxCaauPayloadBytes) {
                CopyError(err_buf, err_cap, "Source audio file is empty or exceeds size limit: " + srcStr);
                return 3;
            }
            rawBytes.resize(static_cast<size_t>(sz));
            ifs.seekg(0, std::ios::beg);
            if (!ifs.read(reinterpret_cast<char*>(rawBytes.data()), sz)) {
                CopyError(err_buf, err_cap, "Failed reading source audio file: " + srcStr);
                return 4;
            }
        }

        // Probe native metadata with miniaudio decoder.
        ma_decoder probe{};
        ma_decoder_config probeCfg = ma_decoder_config_init(ma_format_f32, 0, 0);
        if (ma_decoder_init_memory(rawBytes.data(), rawBytes.size(), &probeCfg, &probe) != MA_SUCCESS) {
            CopyError(err_buf, err_cap, "Unsupported or corrupted audio source: " + srcStr);
            return 5;
        }
        uint32_t nativeRate = probe.outputSampleRate;
        uint32_t nativeChannels = probe.outputChannels;
        ma_uint64 nativeTotalFrames = 0;
        if (ma_decoder_get_length_in_pcm_frames(&probe, &nativeTotalFrames) != MA_SUCCESS || nativeTotalFrames == 0) {
            std::vector<float> tmp(4096 * std::max(1u, nativeChannels));
            ma_uint64 total = 0;
            while (true) {
                ma_uint64 got = 0;
                ma_result r = ma_decoder_read_pcm_frames(&probe, tmp.data(), 4096, &got);
                total += got;
                if (r != MA_SUCCESS || got < 4096) break;
            }
            nativeTotalFrames = total;
        }
        ma_decoder_uninit(&probe);

        if (nativeTotalFrames == 0 || nativeRate < 8000 || nativeRate > 192000) {
            CopyError(err_buf, err_cap, "Invalid audio stream metadata (0 frames or bad sample rate): " + srcStr);
            return 6;
        }

        double durationSec = static_cast<double>(nativeTotalFrames) / static_cast<double>(nativeRate);
        uint8_t resolvedMode = (load_mode == CA_AUDIO_LOAD_PRELOAD) ? CA_AUDIO_LOAD_PRELOAD
                             : (load_mode == CA_AUDIO_LOAD_STREAM)  ? CA_AUDIO_LOAD_STREAM
                             : (durationSec <= 5.0 ? CA_AUDIO_LOAD_PRELOAD : CA_AUDIO_LOAD_STREAM);

        uint64_t srcHash = Fnv1a64(rawBytes.data(), rawBytes.size());
        ca_audio_caau_header_t header{};
        header.format_version = kCaauVersion;
        header.load_mode = resolvedMode;
        header.payload_offset = kCaauHeaderSize;
        header.source_hash64 = srcHash;

        std::vector<float> decodedPcm;
        const uint8_t* payloadPtr = nullptr;
        size_t payloadBytes = 0;

        if (resolvedMode == CA_AUDIO_LOAD_PRELOAD) {
            uint32_t outRate = (target_sample_rate >= 8000 && target_sample_rate <= 192000) ? target_sample_rate : 48000;
            uint16_t outCh = force_mono ? 1 : static_cast<uint16_t>(std::clamp(nativeChannels, 1u, 2u));

            ma_decoder dec{};
            ma_decoder_config decCfg = ma_decoder_config_init(ma_format_f32, outCh, outRate);
            if (ma_decoder_init_memory(rawBytes.data(), rawBytes.size(), &decCfg, &dec) != MA_SUCCESS) {
                CopyError(err_buf, err_cap, "Failed decoding audio for Preload: " + srcStr);
                return 7;
            }
            std::vector<float> chunk(4096 * outCh);
            uint64_t totalOutFrames = 0;
            while (true) {
                ma_uint64 got = 0;
                ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 4096, &got);
                if (got > 0) {
                    decodedPcm.insert(decodedPcm.end(), chunk.begin(), chunk.begin() + static_cast<size_t>(got * outCh));
                    totalOutFrames += got;
                }
                if (r != MA_SUCCESS || got < 4096) break;
            }
            ma_decoder_uninit(&dec);
            if (totalOutFrames == 0) {
                CopyError(err_buf, err_cap, "Decoded 0 PCM frames from: " + srcStr);
                return 8;
            }

            header.sample_rate = outRate;
            header.channels = outCh;
            header.encoding = CA_AUDIO_ENC_PCM_F32;
            header.total_frames = totalOutFrames;
            header.loop_start_frame = loop_start_frame;
            header.loop_end_frame = loop_end_frame;
            payloadPtr = reinterpret_cast<const uint8_t*>(decodedPcm.data());
            payloadBytes = decodedPcm.size() * sizeof(float);
            header.payload_bytes = payloadBytes;
        } else {
            header.sample_rate = nativeRate;
            header.channels = static_cast<uint16_t>(std::clamp(nativeChannels, 1u, 2u));
            header.encoding = DetectSourceEncoding(srcStr, rawBytes);
            header.total_frames = nativeTotalFrames;
            header.loop_start_frame = loop_start_frame;
            header.loop_end_frame = loop_end_frame;
            payloadPtr = rawBytes.data();
            payloadBytes = rawBytes.size();
            header.payload_bytes = payloadBytes;
        }

        if (header.loop_start_frame >= header.total_frames ||
            (header.loop_end_frame != 0 && (header.loop_end_frame <= header.loop_start_frame || header.loop_end_frame > header.total_frames))) {
            CopyError(err_buf, err_cap, "Loop frame range exceeds totalFrames in: " + srcStr);
            return 9;
        }

        uint8_t hdrBytes[kCaauHeaderSize];
        SerializeCaauHeader(header, hdrBytes);
        std::string writeErr;
        if (!WriteFileAtomic(dstStr, hdrBytes, payloadPtr, payloadBytes, writeErr)) {
            CopyError(err_buf, err_cap, writeErr);
            return 10;
        }
        return 0;
    } catch (const std::exception& ex) {
        CopyError(err_buf, err_cap, std::string("Exception importing audio: ") + ex.what());
        return 11;
    } catch (...) {
        CopyError(err_buf, err_cap, "Unknown exception importing audio");
        return 11;
    }
}

CA_AUDIO_API int32_t ca_audio_read_caau_header(
    const char* caau_path_utf8,
    ca_audio_caau_header_t* out_header,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::audio;
    try {
        if (!caau_path_utf8 || !out_header) {
            CopyError(err_buf, err_cap, "Invalid arguments to ca_audio_read_caau_header");
            return 1;
        }
        std::ifstream ifs(std::filesystem::u8path(caau_path_utf8), std::ios::binary | std::ios::ate);
        if (!ifs) {
            CopyError(err_buf, err_cap, std::string("Cannot open CAAU file: ") + caau_path_utf8);
            return 2;
        }
        auto fileSize = ifs.tellg();
        if (fileSize < static_cast<std::streampos>(kCaauHeaderSize)) {
            CopyError(err_buf, err_cap, std::string("CAAU file smaller than 64-byte header: ") + caau_path_utf8);
            return 3;
        }
        uint8_t hdr[kCaauHeaderSize];
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(hdr), kCaauHeaderSize)) {
            CopyError(err_buf, err_cap, std::string("Failed reading CAAU header: ") + caau_path_utf8);
            return 4;
        }
        std::string parseErr;
        if (!ParseAndValidateCaauHeader(hdr, static_cast<size_t>(fileSize), *out_header, parseErr)) {
            CopyError(err_buf, err_cap, parseErr + " (" + caau_path_utf8 + ")");
            return 5;
        }
        return 0;
    } catch (const std::exception& ex) {
        CopyError(err_buf, err_cap, std::string("Exception reading CAAU header: ") + ex.what());
        return 6;
    } catch (...) {
        CopyError(err_buf, err_cap, "Unknown exception reading CAAU header");
        return 6;
    }
}

CA_AUDIO_API int32_t ca_audio_load_clip_caau(
    ca_audio_engine_t* engine,
    const char* caau_path_utf8,
    uint32_t* out_clip_id,
    char* err_buf,
    int32_t err_cap) {
    using namespace cascaded::audio;
    try {
        if (!engine || !caau_path_utf8 || !out_clip_id) {
            CopyError(err_buf, err_cap, "Invalid arguments to ca_audio_load_clip_caau");
            return 1;
        }
        std::ifstream ifs(std::filesystem::u8path(caau_path_utf8), std::ios::binary | std::ios::ate);
        if (!ifs) {
            CopyError(err_buf, err_cap, std::string("Cannot open CAAU file: ") + caau_path_utf8);
            return 2;
        }
        auto fileSize = ifs.tellg();
        if (fileSize < static_cast<std::streampos>(kCaauHeaderSize)) {
            CopyError(err_buf, err_cap, std::string("CAAU file truncated: ") + caau_path_utf8);
            return 3;
        }
        if (static_cast<uint64_t>(fileSize) > kMaxCaauPayloadBytes + kCaauHeaderSize + 1024ULL * 1024ULL) {
            CopyError(err_buf, err_cap, std::string("CAAU file exceeds safety limit: ") + caau_path_utf8);
            return 5;
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(bytes.data()), fileSize)) {
            CopyError(err_buf, err_cap, std::string("Failed reading CAAU file: ") + caau_path_utf8);
            return 4;
        }
        ca_audio_caau_header_t hdr{};
        std::string parseErr;
        if (!ParseAndValidateCaauHeader(bytes.data(), bytes.size(), hdr, parseErr)) {
            CopyError(err_buf, err_cap, parseErr + " (" + caau_path_utf8 + ")");
            return 5;
        }

        std::lock_guard<std::mutex> lk(engine->clipManageMutex);
        uint32_t freeIdx = kMaxClips;
        for (int pass = 0; pass < 2 && freeIdx >= kMaxClips; ++pass) {
            for (uint32_t i = 0; i < kMaxClips; ++i) {
                if (engine->clips[i].state.load(std::memory_order_acquire) == static_cast<uint32_t>(ClipState::Free)) {
                    freeIdx = i;
                    break;
                }
            }
            if (freeIdx >= kMaxClips && pass == 0) {
                // Reclaim any Stream clips marked UnloadingRtDone synchronously before failing.
                engine->PumpStreamsOnce();
            }
        }
        if (freeIdx >= kMaxClips) {
            CopyError(err_buf, err_cap, "Clip table full (max 256 clips)");
            return 6;
        }

        auto& slot = engine->clips[freeIdx];
        slot.pcmFloat.clear();
        slot.encodedRaw.clear();
        slot.sampleRate = hdr.sample_rate;
        slot.channels = hdr.channels;
        slot.loadMode = hdr.load_mode;
        slot.encoding = hdr.encoding;
        slot.totalFrames = hdr.total_frames;
        slot.loopStart = hdr.loop_start_frame;
        slot.loopEnd = hdr.loop_end_frame;

        const uint8_t* payload = bytes.data() + hdr.payload_offset;
        if (hdr.load_mode == CA_AUDIO_LOAD_PRELOAD) {
            size_t totalSamples = static_cast<size_t>(hdr.total_frames) * static_cast<size_t>(hdr.channels);
            slot.pcmFloat.resize(totalSamples);
            if (hdr.encoding == CA_AUDIO_ENC_PCM_F32) {
                std::memcpy(slot.pcmFloat.data(), payload, totalSamples * sizeof(float));
            } else {
                const auto* src16 = reinterpret_cast<const int16_t*>(payload);
                for (size_t s = 0; s < totalSamples; ++s) {
                    slot.pcmFloat[s] = static_cast<float>(src16[s]) / 32768.0f;
                }
            }
        } else {
            slot.encodedRaw.assign(payload, payload + static_cast<size_t>(hdr.payload_bytes));
        }

        uint32_t id = engine->nextClipId.fetch_add(1, std::memory_order_relaxed);
        slot.clipId = id;
        slot.state.store(static_cast<uint32_t>(ClipState::Ready), std::memory_order_release);
        *out_clip_id = id;
        return 0;
    } catch (const std::exception& ex) {
        CopyError(err_buf, err_cap, std::string("Exception loading CAAU clip: ") + ex.what());
        return 7;
    } catch (...) {
        CopyError(err_buf, err_cap, "Unknown exception loading CAAU clip");
        return 7;
    }
}

CA_AUDIO_API int32_t ca_audio_load_clip_pcm(
    ca_audio_engine_t* engine,
    const float* interleaved_pcm,
    uint64_t frame_count,
    uint32_t sample_rate,
    uint16_t channels,
    uint64_t loop_start_frame,
    uint64_t loop_end_frame,
    uint32_t* out_clip_id) {
    using namespace cascaded::audio;
    try {
        if (!engine || !interleaved_pcm || frame_count == 0 || !out_clip_id ||
            sample_rate < 8000 || sample_rate > 192000 || (channels != 1 && channels != 2)) {
            return 1;
        }
        const uint64_t maxFrames = kMaxCaauPayloadBytes / (static_cast<uint64_t>(channels) * sizeof(float));
        if (frame_count > maxFrames) return 1;

        std::lock_guard<std::mutex> lk(engine->clipManageMutex);
        uint32_t freeIdx = kMaxClips;
        for (int pass = 0; pass < 2 && freeIdx >= kMaxClips; ++pass) {
            for (uint32_t i = 0; i < kMaxClips; ++i) {
                if (engine->clips[i].state.load(std::memory_order_acquire) == static_cast<uint32_t>(ClipState::Free)) {
                    freeIdx = i;
                    break;
                }
            }
            if (freeIdx >= kMaxClips && pass == 0) {
                engine->PumpStreamsOnce();
            }
        }
        if (freeIdx >= kMaxClips) return 2;

        auto& slot = engine->clips[freeIdx];
        slot.encodedRaw.clear();
        slot.sampleRate = sample_rate;
        slot.channels = channels;
        slot.loadMode = CA_AUDIO_LOAD_PRELOAD;
        slot.encoding = CA_AUDIO_ENC_PCM_F32;
        slot.totalFrames = frame_count;
        slot.loopStart = (loop_start_frame < frame_count) ? loop_start_frame : 0;
        slot.loopEnd = (loop_end_frame > slot.loopStart && loop_end_frame <= frame_count) ? loop_end_frame : 0;
        slot.pcmFloat.assign(interleaved_pcm, interleaved_pcm + static_cast<size_t>(frame_count) * static_cast<size_t>(channels));
        uint32_t id = engine->nextClipId.fetch_add(1, std::memory_order_relaxed);
        slot.clipId = id;
        slot.state.store(static_cast<uint32_t>(ClipState::Ready), std::memory_order_release);
        *out_clip_id = id;
        return 0;
    } catch (...) {
        return 3;
    }
}

CA_AUDIO_API void ca_audio_unload_clip(ca_audio_engine_t* engine, uint32_t clip_id) {
    using namespace cascaded::audio;
    if (!engine || clip_id == 0) return;
    std::lock_guard<std::mutex> lk(engine->clipManageMutex);
    for (uint32_t i = 0; i < kMaxClips; ++i) {
        if (engine->clips[i].state.load(std::memory_order_acquire) == static_cast<uint32_t>(ClipState::Ready) &&
            engine->clips[i].clipId == clip_id) {
            engine->clips[i].state.store(static_cast<uint32_t>(ClipState::Unloading), std::memory_order_release);
            engine->pendingClipUnloads.fetch_add(1, std::memory_order_release);
            MixerCommand cmd{};
            cmd.kind = CmdKind::UnloadClip;
            cmd.clipSlot = i;
            engine->PushCommand(cmd);
            engine->WakeStreamThread();
            break;
        }
    }
}

CA_AUDIO_API uint32_t ca_audio_play(ca_audio_engine_t* engine, const ca_audio_play_params_t* params) {
    using namespace cascaded::audio;
    if (!engine || !params || params->clip_id == 0) return 0;

    uint32_t foundSlot = kMaxClips;
    uint32_t handle = 0;
    int32_t streamSlot = -1;
    {
        std::lock_guard<std::mutex> lk(engine->clipManageMutex);
        uint8_t loadMode = CA_AUDIO_LOAD_PRELOAD;
        for (uint32_t i = 0; i < kMaxClips; ++i) {
            if (engine->clips[i].state.load(std::memory_order_acquire) == static_cast<uint32_t>(ClipState::Ready) &&
                engine->clips[i].clipId == params->clip_id) {
                foundSlot = i;
                loadMode = engine->clips[i].loadMode;
                break;
            }
        }
        if (foundSlot >= kMaxClips) return 0;

        handle = engine->nextVoiceHandle.fetch_add(1, std::memory_order_relaxed);
        if (handle == 0) handle = engine->nextVoiceHandle.fetch_add(1, std::memory_order_relaxed);

        if (loadMode == CA_AUDIO_LOAD_STREAM) {
            streamSlot = engine->ReserveStreamSlot(foundSlot, handle, params->loop != 0);
            if (streamSlot < 0) return 0;
        }
    }

    int32_t revByte = static_cast<int32_t>(std::round(std::clamp(SanitizeFinite(params->reverb_send, 0.0f), 0.0f, 1.0f) * 255.0f));
    int32_t flags = (params->loop ? 1 : 0)
                  | (params->spatial ? 2 : 0)
                  | (params->allow_virtualize ? 4 : 0)
                  | ((revByte & 0xFF) << 8);

    MixerCommand cmd{};
    cmd.kind = CmdKind::Play;
    cmd.handle = handle;
    cmd.clipSlot = foundSlot;
    cmd.streamSlot = streamSlot;
    cmd.i0 = params->bus;
    cmd.i1 = params->priority;
    cmd.i2 = flags;
    cmd.i3 = params->attenuation;
    cmd.f0 = params->gain;
    cmd.f1 = params->pitch;
    cmd.f2 = params->pos_x;
    cmd.f3 = params->pos_y;
    cmd.f4 = params->pos_z;
    cmd.f5 = params->min_distance;
    cmd.f6 = params->max_distance;
    cmd.f7 = params->occlusion;
    if (!engine->PushCommand(cmd)) {
        if (streamSlot >= 0) {
            engine->ReleaseStreamSlotFromRt(streamSlot);
            engine->WakeStreamThread();
        }
        return 0;
    }
    return handle;
}

CA_AUDIO_API void ca_audio_stop_voice(ca_audio_engine_t* engine, uint32_t voice_handle) {
    if (!engine || voice_handle == 0) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::StopVoice;
    cmd.handle = voice_handle;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_stop_all(ca_audio_engine_t* engine) {
    if (!engine) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::StopAll;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_set_paused(ca_audio_engine_t* engine, int32_t paused) {
    if (!engine) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::SetPaused;
    cmd.i0 = paused ? 1 : 0;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_set_voice_transform(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    float pos_x, float pos_y, float pos_z,
    float occlusion) {
    if (!engine || voice_handle == 0) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::SetVoiceTransform;
    cmd.handle = voice_handle;
    cmd.f0 = pos_x;
    cmd.f1 = pos_y;
    cmd.f2 = pos_z;
    cmd.f3 = occlusion;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_set_voice_gain_pitch(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    float gain,
    float pitch) {
    if (!engine || voice_handle == 0) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::SetVoiceGainPitch;
    cmd.handle = voice_handle;
    cmd.f0 = gain;
    cmd.f1 = pitch;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_set_listener(ca_audio_engine_t* engine, const ca_audio_listener_t* listener) {
    if (!engine || !listener) return;
    std::lock_guard<std::mutex> lk(engine->listenerWriteMutex);
    uint64_t seq = engine->listenerSeq.load(std::memory_order_relaxed);
    engine->listenerSeq.store(seq + 1, std::memory_order_release);
    engine->listenerPublished = *listener;
    engine->listenerSeq.store(seq + 2, std::memory_order_release);
}

CA_AUDIO_API void ca_audio_set_bus_params(
    ca_audio_engine_t* engine,
    int32_t bus,
    float gain,
    int32_t mute,
    int32_t solo,
    int32_t filter_type,
    float filter_cutoff_hz,
    float reverb_send) {
    if (!engine) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::SetBusParams;
    cmd.i0 = bus;
    cmd.i1 = mute ? 1 : 0;
    cmd.i2 = solo ? 1 : 0;
    cmd.i3 = filter_type;
    cmd.f0 = gain;
    cmd.f1 = filter_cutoff_hz;
    cmd.f2 = reverb_send;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_set_ducking(
    ca_audio_engine_t* engine,
    int32_t enabled,
    float threshold,
    float duck_gain,
    float attack_ms,
    float release_ms) {
    if (!engine) return;
    cascaded::audio::MixerCommand cmd{};
    cmd.kind = cascaded::audio::CmdKind::SetDucking;
    cmd.i0 = enabled ? 1 : 0;
    cmd.f0 = threshold;
    cmd.f1 = duck_gain;
    cmd.f2 = attack_ms;
    cmd.f3 = release_ms;
    engine->PushCommand(cmd);
}

CA_AUDIO_API void ca_audio_pump_streams(ca_audio_engine_t* engine) {
    if (!engine) return;
    engine->PumpStreamsOnce();
}

CA_AUDIO_API int32_t ca_audio_render_offline(
    ca_audio_engine_t* engine,
    float* out_interleaved_stereo,
    uint32_t frame_count) {
    if (!engine || !out_interleaved_stereo || frame_count == 0) return 1;
    if (engine->deviceInitialized) return 2; // Offline render only allowed when real audio device is not active.
    uint32_t offset = 0;
    while (offset < frame_count) {
        uint32_t chunk = std::min(frame_count - offset, cascaded::audio::kMaxBlockFrames);
        engine->RenderBlockRt(out_interleaved_stereo + offset * 2, chunk);
        offset += chunk;
    }
    return 0;
}

CA_AUDIO_API void ca_audio_get_stats(ca_audio_engine_t* engine, ca_audio_stats_t* out_stats) {
    if (!engine || !out_stats) return;
    out_stats->active_voices = engine->statActiveVoices.load(std::memory_order_relaxed);
    out_stats->virtual_voices = engine->statVirtualVoices.load(std::memory_order_relaxed);
    out_stats->dropped_commands = engine->droppedCommands.load(std::memory_order_relaxed);
    out_stats->stream_underruns = engine->statStreamUnderruns.load(std::memory_order_relaxed);
    out_stats->rendered_frames = engine->statRenderedFrames.load(std::memory_order_relaxed);
    out_stats->actual_device_mode = engine->actualDeviceMode;
    out_stats->voice_bus_rms = engine->statVoiceBusRms.load(std::memory_order_relaxed);
    out_stats->bgm_duck_gain = engine->statBgmDuckGain.load(std::memory_order_relaxed);
}

CA_AUDIO_API int32_t ca_audio_get_voice_cursor(
    ca_audio_engine_t* engine,
    uint32_t voice_handle,
    double* out_cursor_frames,
    int32_t* out_is_virtual) {
    if (!engine || voice_handle == 0 || !out_cursor_frames || !out_is_virtual) return 0;
    for (uint32_t i = 0; i < ca_audio_engine::kCursorCacheSize; ++i) {
        if (engine->cursorSnapshots[i].handle.load(std::memory_order_relaxed) == voice_handle) {
            *out_cursor_frames = engine->cursorSnapshots[i].cursor.load(std::memory_order_relaxed);
            *out_is_virtual = engine->cursorSnapshots[i].isVirtual.load(std::memory_order_relaxed);
            return 1;
        }
    }
    return 0;
}

} // extern "C"
