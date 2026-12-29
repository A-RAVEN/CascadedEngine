// Standalone offline deterministic test suite for Packages/Audio C++20 real-time mixer core.
// Zero audio hardware required; proves zero heap allocations in RenderBlock via thread-local operator new probe.
#include "AudioNativeApi.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <string>
#include <vector>

namespace {

thread_local bool g_CountRtAllocs = false;
thread_local uint64_t g_RtAllocCount = 0;

} // namespace

void* operator new(std::size_t size) {
    if (g_CountRtAllocs) ++g_RtAllocCount;
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    if (g_CountRtAllocs) ++g_RtAllocCount;
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr float kPi = 3.14159265358979323846f;

void Require(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL AudioMixerTests: " << msg << std::endl;
        std::exit(1);
    }
}

void WriteWavFile(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels, uint32_t frames, float freqHz, float amp = 0.5f) {
    std::vector<int16_t> pcm(static_cast<size_t>(frames) * channels);
    for (uint32_t i = 0; i < frames; ++i) {
        float s = amp * std::sin(2.0f * kPi * freqHz * static_cast<float>(i) / static_cast<float>(sampleRate));
        int16_t q = static_cast<int16_t>(std::max(-32767.0f, std::min(32767.0f, s * 32767.0f)));
        for (uint16_t c = 0; c < channels; ++c) pcm[i * channels + c] = q;
    }
    uint32_t dataBytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    uint32_t riffSize = 36 + dataBytes;
    uint32_t byteRate = sampleRate * channels * 2;
    uint16_t blockAlign = channels * 2;
    uint16_t bitsPerSample = 16;
    uint16_t pcmFmt = 1;
    uint32_t fmtChunkSize = 16;

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    Require(ofs.good(), "Failed opening wav file for write");
    ofs.write("RIFF", 4);
    ofs.write(reinterpret_cast<const char*>(&riffSize), 4);
    ofs.write("WAVE", 4);
    ofs.write("fmt ", 4);
    ofs.write(reinterpret_cast<const char*>(&fmtChunkSize), 4);
    ofs.write(reinterpret_cast<const char*>(&pcmFmt), 2);
    ofs.write(reinterpret_cast<const char*>(&channels), 2);
    ofs.write(reinterpret_cast<const char*>(&sampleRate), 4);
    ofs.write(reinterpret_cast<const char*>(&byteRate), 4);
    ofs.write(reinterpret_cast<const char*>(&blockAlign), 2);
    ofs.write(reinterpret_cast<const char*>(&bitsPerSample), 2);
    ofs.write("data", 4);
    ofs.write(reinterpret_cast<const char*>(&dataBytes), 4);
    ofs.write(reinterpret_cast<const char*>(pcm.data()), dataBytes);
}

std::pair<float, float> ComputeStereoRms(const std::vector<float>& interleaved, size_t startFrame = 0) {
    size_t totalFrames = interleaved.size() / 2;
    if (startFrame >= totalFrames) return {0.0f, 0.0f};
    double sumL = 0.0, sumR = 0.0;
    size_t count = totalFrames - startFrame;
    for (size_t i = startFrame; i < totalFrames; ++i) {
        double l = interleaved[i * 2 + 0];
        double r = interleaved[i * 2 + 1];
        sumL += l * l;
        sumR += r * r;
    }
    return {
        static_cast<float>(std::sqrt(sumL / static_cast<double>(count))),
        static_cast<float>(std::sqrt(sumR / static_cast<double>(count)))
    };
}

ca_audio_play_params_t DefaultPlay(uint32_t clipId) {
    ca_audio_play_params_t p{};
    p.clip_id = clipId;
    p.bus = CA_AUDIO_BUS_SFX;
    p.gain = 1.0f;
    p.pitch = 1.0f;
    p.priority = 10;
    p.loop = 1;
    p.spatial = 0;
    p.allow_virtualize = 1;
    p.min_distance = 1.0f;
    p.max_distance = 20.0f;
    p.attenuation = CA_AUDIO_ATTEN_INVERSE;
    p.occlusion = 0.0f;
    p.reverb_send = 0.0f;
    return p;
}

void TestCaauImportPreloadStreamAndErrors(const std::filesystem::path& tempDir) {
    auto shortWav = tempDir / "short.wav";
    auto shortAud = tempDir / "short.aud";
    auto longWav = tempDir / "long.wav";
    auto longAud = tempDir / "long.aud";
    auto badWav = tempDir / "corrupt.wav";
    auto badAud = tempDir / "corrupt.aud";

    WriteWavFile(shortWav, 22050, 2, 11025, 440.0f, 0.6f); // 0.5s stereo 22.05kHz -> auto Preload + forceMono + resample 48kHz
    WriteWavFile(longWav, 24000, 1, 24000 * 6, 330.0f, 0.5f); // 6.0s -> auto Stream
    {
        std::ofstream ofs(badWav, std::ios::binary);
        ofs.write("RIFF\x10\x00\x00\x00WAVEfmt truncated", 25);
    }

    char err[256] = {};
    int rc = ca_audio_import_to_caau(shortWav.string().c_str(), shortAud.string().c_str(), CA_AUDIO_LOAD_AUTO, 1, 48000, 0, 0, err, sizeof(err));
    Require(rc == 0, "Short WAV Preload import failed");

    ca_audio_caau_header_t hdr{};
    rc = ca_audio_read_caau_header(shortAud.string().c_str(), &hdr, err, sizeof(err));
    Require(rc == 0 && hdr.format_version == 1 && hdr.load_mode == CA_AUDIO_LOAD_PRELOAD &&
            hdr.encoding == CA_AUDIO_ENC_PCM_F32 && hdr.sample_rate == 48000 && hdr.channels == 1 && hdr.total_frames >= 23000,
            "Short CAAU header mismatch (expected Preload 48kHz mono PCM_F32)");

    rc = ca_audio_import_to_caau(longWav.string().c_str(), longAud.string().c_str(), CA_AUDIO_LOAD_AUTO, 0, 48000, 0, 0, err, sizeof(err));
    Require(rc == 0, "Long WAV Stream import failed");
    rc = ca_audio_read_caau_header(longAud.string().c_str(), &hdr, err, sizeof(err));
    Require(rc == 0 && hdr.load_mode == CA_AUDIO_LOAD_STREAM && hdr.encoding == CA_AUDIO_ENC_WAV && hdr.total_frames == 24000 * 6,
            "Long CAAU header mismatch (expected Stream WAV)");
    auto origSize = std::filesystem::file_size(longWav);
    auto streamAudSize = std::filesystem::file_size(longAud);
    Require(streamAudSize == origSize + 64, "Stream CAAU should wrap raw payload without PCM expansion");

    rc = ca_audio_import_to_caau(badWav.string().c_str(), badAud.string().c_str(), CA_AUDIO_LOAD_AUTO, 0, 48000, 0, 0, err, sizeof(err));
    Require(rc != 0 && std::strlen(err) > 0, "Corrupt WAV must fail import with diagnostic message");

    // Truncated .aud header must fail read cleanly
    auto truncAud = tempDir / "trunc.aud";
    {
        std::ofstream ofs(truncAud, std::ios::binary);
        ofs.write("CAAU\x01\x00\x00\x00short", 13);
    }
    rc = ca_audio_read_caau_header(truncAud.string().c_str(), &hdr, err, sizeof(err));
    Require(rc != 0 && std::strlen(err) > 0, "Truncated CAAU must fail header validation");

    // Stream playback in offline mixer mode
    ca_audio_config_t cfg{48000, 16, 16, CA_AUDIO_DEVICE_OFFLINE, 8.0f};
    auto* eng = ca_audio_engine_create(&cfg);
    Require(eng != nullptr, "Failed creating offline engine");
    uint32_t streamClipId = 0;
    rc = ca_audio_load_clip_caau(eng, longAud.string().c_str(), &streamClipId, err, sizeof(err));
    Require(rc == 0 && streamClipId != 0, "Failed loading Stream CAAU");
    auto p = DefaultPlay(streamClipId);
    p.bus = CA_AUDIO_BUS_BGM;
    uint32_t vh = ca_audio_play(eng, &p);
    Require(vh != 0, "Failed playing Stream clip");
    ca_audio_pump_streams(eng);

    std::vector<float> buf(4096 * 2, 0.0f);
    g_RtAllocCount = 0;
    g_CountRtAllocs = true;
    rc = ca_audio_render_offline(eng, buf.data(), 4096);
    g_CountRtAllocs = false;
    Require(rc == 0 && g_RtAllocCount == 0, "Stream offline render failed or allocated on RT thread");
    auto [rmsL, rmsR] = ComputeStereoRms(buf, 512);
    Require(rmsL > 0.15f && rmsR > 0.15f, "Stream render produced silent output");
    ca_audio_engine_destroy(eng);
    std::cout << "PASS: TestCaauImportPreloadStreamAndErrors (rtAllocs=0, streamRms=" << rmsL << ")\n";
}

void TestZeroAllocDeClickLimiterAndNanSanitization() {
    ca_audio_config_t cfg{48000, 32, 32, CA_AUDIO_DEVICE_OFFLINE, 10.0f};
    auto* eng = ca_audio_engine_create(&cfg);
    Require(eng != nullptr, "Engine create failed");

    // 440Hz full-scale sine PCM
    std::vector<float> sine(48000);
    for (size_t i = 0; i < sine.size(); ++i)
        sine[i] = std::sin(2.0f * kPi * 440.0f * static_cast<float>(i) / 48000.0f);
    uint32_t clipId = 0;
    Require(ca_audio_load_clip_pcm(eng, sine.data(), sine.size(), 48000, 1, 0, 0, &clipId) == 0, "Load PCM failed");

    // 1. De-click test on hard stop: max adjacent sample delta must stay bounded (no step discontinuity).
    auto p = DefaultPlay(clipId);
    p.gain = 0.8f;
    uint32_t vh = ca_audio_play(eng, &p);
    std::vector<float> warm(1024 * 2, 0.0f);
    std::vector<float> stopBuf(1024 * 2, 0.0f);

    g_RtAllocCount = 0;
    g_CountRtAllocs = true;
    Require(ca_audio_render_offline(eng, warm.data(), 1024) == 0, "Warm render failed");
    g_CountRtAllocs = false;
    Require(g_RtAllocCount == 0, "Heap allocation occurred during RenderOffline!");

    ca_audio_stop_voice(eng, vh);
    g_RtAllocCount = 0;
    g_CountRtAllocs = true;
    Require(ca_audio_render_offline(eng, stopBuf.data(), 1024) == 0, "Stop render failed");
    g_CountRtAllocs = false;
    Require(g_RtAllocCount == 0, "Heap allocation occurred during Stop RenderOffline!");

    float maxDelta = 0.0f;
    float prevL = warm[warm.size() - 2];
    for (size_t i = 0; i < 1024; ++i) {
        float curL = stopBuf[i * 2];
        maxDelta = std::max(maxDelta, std::fabs(curL - prevL));
        prevL = curL;
    }
    // 440Hz @ 48kHz @ 0.8 amp natural max slope is ~0.046/sample; un-ramped hard cut jumps up to ~0.8!
    Require(maxDelta < 0.12f, "Hard stop caused click discontinuity (maxDelta too large)");
    auto [tailL, tailR] = ComputeStereoRms(stopBuf, 700);
    Require(tailL < 0.01f && tailR < 0.01f, "Stopped voice did not fade out to silence");

    // 2. Master Limiter + NaN/Inf sanitization: stack 16 loud voices + inject NaN/Inf gain/position.
    for (int i = 0; i < 16; ++i) {
        auto loud = DefaultPlay(clipId);
        loud.gain = 2.0f;
        ca_audio_play(eng, &loud);
    }
    auto nanP = DefaultPlay(clipId);
    nanP.gain = std::numeric_limits<float>::quiet_NaN();
    nanP.pitch = std::numeric_limits<float>::infinity();
    nanP.pos_x = std::numeric_limits<float>::quiet_NaN();
    nanP.spatial = 1;
    ca_audio_play(eng, &nanP);

    std::vector<float> hot(2048 * 2, 0.0f);
    g_RtAllocCount = 0;
    g_CountRtAllocs = true;
    Require(ca_audio_render_offline(eng, hot.data(), 2048) == 0, "Limiter render failed");
    g_CountRtAllocs = false;
    Require(g_RtAllocCount == 0, "Heap allocation during Limiter render!");

    float peak = 0.0f;
    for (float s : hot) {
        Require(std::isfinite(s), "Non-finite NaN/Inf escaped into audio output!");
        peak = std::max(peak, std::fabs(s));
    }
    Require(peak > 0.85f && peak <= 1.0f, "Master soft limiter failed to bound hot mix to <= 1.0");
    ca_audio_engine_destroy(eng);
    std::cout << "PASS: TestZeroAllocDeClickLimiterAndNanSanitization (maxDelta=" << maxDelta << ", peak=" << peak << ", rtAllocs=0)\n";
}

void TestSpatialPanningAttenuationFilterDuckingAndReverb() {
    ca_audio_config_t cfg{48000, 32, 32, CA_AUDIO_DEVICE_OFFLINE, 5.0f};
    auto* eng = ca_audio_engine_create(&cfg);

    // 4kHz high-frequency sine for lowpass / occlusion sensitivity
    std::vector<float> hiSine(48000);
    for (size_t i = 0; i < hiSine.size(); ++i)
        hiSine[i] = 0.5f * std::sin(2.0f * kPi * 4000.0f * static_cast<float>(i) / 48000.0f);
    uint32_t hiClip = 0;
    Require(ca_audio_load_clip_pcm(eng, hiSine.data(), hiSine.size(), 48000, 1, 0, 0, &hiClip) == 0, "Load hiClip failed");

    ca_audio_listener_t listener{0, 0, 0, 0, 0, -1, 0, 1, 0}; // RH Y-up: +X is RIGHT, -X is LEFT
    ca_audio_set_listener(eng, &listener);

    // 1. Right panning (+5, 0, 0)
    auto p = DefaultPlay(hiClip);
    p.spatial = 1;
    p.pos_x = 5.0f;
    p.min_distance = 1.0f;
    p.max_distance = 30.0f;
    uint32_t vh = ca_audio_play(eng, &p);
    std::vector<float> buf(2048 * 2, 0.0f);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [rightPosL, rightPosR] = ComputeStereoRms(buf, 512);
    Require(rightPosR > rightPosL * 5.0f && rightPosR > 0.04f, "Source at +X must pan strongly to right channel");

    // 2. Left panning (-5, 0, 0)
    ca_audio_set_voice_transform(eng, vh, -5.0f, 0.0f, 0.0f, 0.0f);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [leftPosL, leftPosR] = ComputeStereoRms(buf, 512);
    Require(leftPosL > leftPosR * 5.0f && leftPosL > 0.04f, "Source at -X must pan strongly to left channel");

    // 3. Distance attenuation (dist=2 vs dist=15)
    ca_audio_set_voice_transform(eng, vh, 0.0f, 0.0f, -2.0f, 0.0f);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [nearL, nearR] = ComputeStereoRms(buf, 512);
    ca_audio_set_voice_transform(eng, vh, 0.0f, 0.0f, -15.0f, 0.0f);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [farL, farR] = ComputeStereoRms(buf, 512);
    Require(nearL > farL * 3.0f, "Farther 3D source must attenuate strictly below near source");

    // 4. Occlusion low-pass attenuation on 4kHz sine
    ca_audio_set_voice_transform(eng, vh, 0.0f, 0.0f, -2.0f, 1.0f);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [occL, occR] = ComputeStereoRms(buf, 512);
    Require(occL < nearL * 0.25f, "Full occlusion must strongly attenuate 4kHz signal via lowpass + gain");
    ca_audio_stop_all(eng);
    ca_audio_render_offline(eng, buf.data(), 1024);

    // 5. Sidechain Ducking (Voice bus ducks BGM bus)
    ca_audio_set_ducking(eng, 1, 0.05f, 0.25f, 10.0f, 100.0f);
    auto bgmP = DefaultPlay(hiClip);
    bgmP.bus = CA_AUDIO_BUS_BGM;
    bgmP.gain = 0.5f;
    uint32_t bgmV = ca_audio_play(eng, &bgmP);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto [bgmOpenL, _unused1] = ComputeStereoRms(buf, 512);

    auto voiceP = DefaultPlay(hiClip);
    voiceP.bus = CA_AUDIO_BUS_VOICE;
    voiceP.gain = 0.8f;
    uint32_t voiceV = ca_audio_play(eng, &voiceP);
    for (int k = 0; k < 6; ++k) ca_audio_render_offline(eng, buf.data(), 1024);
    ca_audio_stats_t stDuck{};
    ca_audio_get_stats(eng, &stDuck);
    Require(stDuck.voice_bus_rms > 0.1f && stDuck.bgm_duck_gain < 0.45f, "Voice bus signal must duck BGM gain");

    ca_audio_stop_voice(eng, voiceV);
    for (int k = 0; k < 25; ++k) ca_audio_render_offline(eng, buf.data(), 1024);
    ca_audio_stats_t stRecover{};
    ca_audio_get_stats(eng, &stRecover);
    Require(stRecover.bgm_duck_gain > 0.85f && bgmOpenL > 0.1f, "BGM duck gain must smoothly recover after Voice stops");

    // 6. Reverb Send tail persists briefly after dry voice stops
    ca_audio_stop_voice(eng, bgmV);
    ca_audio_render_offline(eng, buf.data(), 2048);
    auto revP = DefaultPlay(hiClip);
    revP.bus = CA_AUDIO_BUS_SFX;
    revP.reverb_send = 0.8f;
    uint32_t revV = ca_audio_play(eng, &revP);
    ca_audio_render_offline(eng, buf.data(), 2048);
    ca_audio_stop_voice(eng, revV);
    ca_audio_render_offline(eng, buf.data(), 1024); // dry voice fades out
    ca_audio_render_offline(eng, buf.data(), 2048); // reverb tail should remain audible
    auto [revTailL, revTailR] = ComputeStereoRms(buf, 0);
    Require(revTailL > 0.005f && revTailR > 0.005f, "Freeverb send tail did not produce audible decay");

    ca_audio_engine_destroy(eng);
    std::cout << "PASS: TestSpatialPanningAttenuationFilterDuckingAndReverb (duckGain=" << stDuck.bgm_duck_gain << "->" << stRecover.bgm_duck_gain << ")\n";
}

void TestVoiceStealingAndVirtualizationCursorAccuracy() {
    // Small pool of 2 physical voices + 8 virtual voices
    ca_audio_config_t cfg{48000, 2, 8, CA_AUDIO_DEVICE_OFFLINE, 4.0f};
    auto* eng = ca_audio_engine_create(&cfg);

    std::vector<float> tone(48000, 0.25f);
    uint32_t clipId = 0;
    Require(ca_audio_load_clip_pcm(eng, tone.data(), tone.size(), 48000, 1, 0, 0, &clipId) == 0, "Load tone failed");

    // Play 2 low-priority voices, then 1 high-priority voice -> lowest priority voice must demote to virtual!
    auto pLow = DefaultPlay(clipId);
    pLow.priority = 1;
    pLow.gain = 0.2f;
    uint32_t vLow1 = ca_audio_play(eng, &pLow);

    auto pMed = DefaultPlay(clipId);
    pMed.priority = 5;
    pMed.gain = 0.5f;
    uint32_t vMed = ca_audio_play(eng, &pMed);

    std::vector<float> buf(1024 * 2, 0.0f);
    ca_audio_render_offline(eng, buf.data(), 1024);

    auto pHigh = DefaultPlay(clipId);
    pHigh.priority = 20;
    pHigh.gain = 0.9f;
    uint32_t vHigh = ca_audio_play(eng, &pHigh);
    ca_audio_render_offline(eng, buf.data(), 1024);

    ca_audio_stats_t st{};
    ca_audio_get_stats(eng, &st);
    double curLow = 0.0;
    int32_t isVirt = 0;
    Require(st.active_voices == 2 && st.virtual_voices == 1, "Expected 2 active + 1 virtualized voice after steal");
    Require(ca_audio_get_voice_cursor(eng, vLow1, &curLow, &isVirt) == 1 && isVirt == 1, "Low priority voice must be virtualized");

    // Advance 10 blocks while virtualized -> cursor must advance by ~10240 frames!
    for (int k = 0; k < 10; ++k) ca_audio_render_offline(eng, buf.data(), 1024);
    double curAfterVirt = 0.0;
    Require(ca_audio_get_voice_cursor(eng, vLow1, &curAfterVirt, &isVirt) == 1 && isVirt == 1, "Virtual voice vanished unexpectedly");
    Require(std::fabs((curAfterVirt - curLow) - 10240.0) <= 1024.0, "Virtual voice cursor did not track elapsed frames accurately");

    // Stop high priority voice -> virtualized voice must promote back to physical seamlessly!
    ca_audio_stop_voice(eng, vHigh);
    for (int k = 0; k < 4; ++k) ca_audio_render_offline(eng, buf.data(), 1024);
    double curPromoted = 0.0;
    Require(ca_audio_get_voice_cursor(eng, vLow1, &curPromoted, &isVirt) == 1 && isVirt == 0,
            "Virtualized voice did not promote back to physical slot");
    Require(curPromoted > curAfterVirt, "Promoted voice did not resume forward from virtual cursor");

    // Pause freezes cursors and outputs silence
    ca_audio_set_paused(eng, 1);
    for (int k = 0; k < 4; ++k) ca_audio_render_offline(eng, buf.data(), 1024);
    auto [pausedL, pausedR] = ComputeStereoRms(buf, 0);
    Require(pausedL < 1e-5f && pausedR < 1e-5f, "Paused mixer must output silence");
    double curPaused1 = 0.0;
    ca_audio_get_voice_cursor(eng, vLow1, &curPaused1, &isVirt);
    ca_audio_render_offline(eng, buf.data(), 1024);
    double curPaused2 = 0.0;
    ca_audio_get_voice_cursor(eng, vLow1, &curPaused2, &isVirt);
    Require(std::fabs(curPaused2 - curPaused1) < 1e-3, "Paused voice cursor must freeze");

    (void)vMed;
    ca_audio_engine_destroy(eng);
    std::cout << "PASS: TestVoiceStealingAndVirtualizationCursorAccuracy (cur=" << curLow << "->" << curAfterVirt << "->" << curPromoted << ")\n";
}

void WriteMalformedCaau(
    const std::filesystem::path& path,
    uint16_t channels,
    uint8_t loadMode,
    uint8_t encoding,
    uint64_t totalFrames,
    uint64_t payloadBytes) {
    uint8_t hdr[64] = {};
    std::memcpy(hdr, "CAAU", 4);
    auto putU16 = [&](size_t off, uint16_t v) { hdr[off] = static_cast<uint8_t>(v & 0xFFu); hdr[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu); };
    auto putU32 = [&](size_t off, uint32_t v) { for (int i = 0; i < 4; ++i) hdr[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu); };
    auto putU64 = [&](size_t off, uint64_t v) { for (int i = 0; i < 8; ++i) hdr[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu); };
    putU32(4, 1);         // format_version
    putU32(8, 48000);     // sample_rate
    putU16(12, channels); // channels
    hdr[14] = loadMode;
    hdr[15] = encoding;
    putU64(16, totalFrames);
    putU64(24, 0);
    putU64(32, 0);
    putU32(40, 64); // payload_offset
    putU64(44, payloadBytes);
    putU64(52, 0x12345678ULL);

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    Require(ofs.good(), "Failed creating malformed CAAU test file");
    ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    std::vector<uint8_t> zeros(static_cast<size_t>(payloadBytes), 0);
    ofs.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(zeros.size()));
}

void TestAdversarialCaauOverflowStreamReclaimAndBusIsolation(const std::filesystem::path& tempDir) {
    ca_audio_config_t cfg{48000, 16, 16, CA_AUDIO_DEVICE_OFFLINE, 5.0f};
    auto* eng = ca_audio_engine_create(&cfg);
    Require(eng != nullptr, "Failed creating engine for adversarial test");
    char err[256] = {};

    // 1. Blocker #1: 64-bit integer overflow in Preload CAAU header must fail cleanly without bad_alloc or heap over-read.
    auto ovf1 = tempDir / "ovf_f32_ch1.aud";
    auto ovf2 = tempDir / "ovf_f32_ch2.aud";
    auto ovf3 = tempDir / "ovf_i16_ch2.aud";
    WriteMalformedCaau(ovf1, 1, CA_AUDIO_LOAD_PRELOAD, CA_AUDIO_ENC_PCM_F32, 0x4000000000000001ULL, 4);
    WriteMalformedCaau(ovf2, 2, CA_AUDIO_LOAD_PRELOAD, CA_AUDIO_ENC_PCM_F32, 0x8000000000000001ULL, 8);
    WriteMalformedCaau(ovf3, 2, CA_AUDIO_LOAD_PRELOAD, CA_AUDIO_ENC_PCM_I16, 0x4000000000000001ULL, 4);

    for (const auto& bad : {ovf1, ovf2, ovf3}) {
        ca_audio_caau_header_t h{};
        uint32_t cid = 0;
        Require(ca_audio_read_caau_header(bad.string().c_str(), &h, err, sizeof(err)) != 0,
                "Overflow CAAU must be rejected by ca_audio_read_caau_header");
        Require(ca_audio_load_clip_caau(eng, bad.string().c_str(), &cid, err, sizeof(err)) != 0 && cid == 0,
                "Overflow CAAU must be rejected by ca_audio_load_clip_caau without crash");
    }

    // 2. Blocker #2a: 265 Stream load -> play -> unload cycles must reclaim ClipSlots past kMaxClips=256.
    auto streamWav = tempDir / "cycle_stream.wav";
    auto streamAud = tempDir / "cycle_stream.aud";
    WriteWavFile(streamWav, 24000, 1, 24000 * 6, 330.0f, 0.4f);
    Require(ca_audio_import_to_caau(streamWav.string().c_str(), streamAud.string().c_str(),
                                    CA_AUDIO_LOAD_STREAM, 0, 48000, 0, 0, err, sizeof(err)) == 0,
            "Stream cycle import failed");

    std::vector<float> buf(512 * 2, 0.0f);
    for (int iter = 0; iter < 265; ++iter) {
        uint32_t cid = 0;
        int rc = ca_audio_load_clip_caau(eng, streamAud.string().c_str(), &cid, err, sizeof(err));
        Require(rc == 0 && cid != 0, "Stream ClipSlot leaked during 265 load/unload cycles");
        auto p = DefaultPlay(cid);
        p.bus = CA_AUDIO_BUS_BGM;
        uint32_t vh = ca_audio_play(eng, &p);
        Require(vh != 0, "Stream play failed during 265 cycles");
        ca_audio_pump_streams(eng);
        Require(ca_audio_render_offline(eng, buf.data(), 512) == 0, "Render failed in stream cycle");
        ca_audio_unload_clip(eng, cid);
        Require(ca_audio_render_offline(eng, buf.data(), 512) == 0, "Post-unload render failed in stream cycle");
    }

    // 3. Blocker #2b: SPSC command queue saturation must NOT leak StreamSlots or return phantom handles.
    uint32_t satClip = 0;
    Require(ca_audio_load_clip_caau(eng, streamAud.string().c_str(), &satClip, err, sizeof(err)) == 0, "Load satClip failed");
    for (int k = 0; k < 1200; ++k) {
        ca_audio_set_voice_gain_pitch(eng, 999999u, 1.0f, 1.0f);
    }
    int droppedPlayCount = 0;
    for (int k = 0; k < 24; ++k) {
        auto p = DefaultPlay(satClip);
        uint32_t vh = ca_audio_play(eng, &p);
        if (vh == 0) ++droppedPlayCount;
    }
    Require(droppedPlayCount == 24, "Stream ca_audio_play must return 0 when SPSC cmdQueue is saturated");
    ca_audio_stats_t satSt{};
    ca_audio_get_stats(eng, &satSt);
    Require(satSt.dropped_commands >= 24, "dropped_commands counter must record SPSC drops");

    // Drain saturated queue & reclaim stream slots -> playing stream clip must succeed again!
    ca_audio_render_offline(eng, buf.data(), 512);
    ca_audio_pump_streams(eng);
    auto pAfterSat = DefaultPlay(satClip);
    uint32_t vhAfterSat = ca_audio_play(eng, &pAfterSat);
    Require(vhAfterSat != 0, "StreamSlots leaked after SPSC saturation");
    ca_audio_stop_all(eng);
    ca_audio_unload_clip(eng, satClip);
    ca_audio_render_offline(eng, buf.data(), 512);
    ca_audio_pump_streams(eng);

    // 4. Non-blocker #2: Soloing UI bus must silence SFX wet reverb send too (no pre-fader reverb bleed).
    std::vector<float> sine(48000);
    for (size_t i = 0; i < sine.size(); ++i)
        sine[i] = 0.6f * std::sin(2.0f * kPi * 1000.0f * static_cast<float>(i) / 48000.0f);
    uint32_t toneClip = 0;
    Require(ca_audio_load_clip_pcm(eng, sine.data(), sine.size(), 48000, 1, 0, 0, &toneClip) == 0, "Load toneClip failed");
    ca_audio_set_bus_params(eng, CA_AUDIO_BUS_UI, 1.0f, 0, 1, CA_AUDIO_FILTER_NONE, 20000.0f, 0.0f);
    for (int k = 0; k < 4; ++k) ca_audio_render_offline(eng, buf.data(), 512); // settle SFX smoothGain to 0
    auto sfxRev = DefaultPlay(toneClip);
    sfxRev.bus = CA_AUDIO_BUS_SFX;
    sfxRev.reverb_send = 1.0f;
    ca_audio_play(eng, &sfxRev);
    std::vector<float> soloBuf(2048 * 2, 0.0f);
    ca_audio_render_offline(eng, soloBuf.data(), 2048);
    ca_audio_render_offline(eng, soloBuf.data(), 2048);
    auto [soloL, soloR] = ComputeStereoRms(soloBuf, 0);
    Require(soloL < 1e-4f && soloR < 1e-4f, "Soloing UI bus leaked SFX wet reverb return signal");

    // 5. Non-blocker #4: explicit max_virtual_voices == 0 must be honored (not silently replaced with 64).
    ca_audio_engine_destroy(eng);
    ca_audio_config_t noVirtCfg{48000, 1, 0, CA_AUDIO_DEVICE_OFFLINE, 4.0f};
    auto* noVirtEng = ca_audio_engine_create(&noVirtCfg);
    Require(noVirtEng != nullptr, "Failed creating max_virtual_voices=0 engine");
    uint32_t nvClip = 0;
    Require(ca_audio_load_clip_pcm(noVirtEng, sine.data(), sine.size(), 48000, 1, 0, 0, &nvClip) == 0, "Load nvClip failed");
    auto p1 = DefaultPlay(nvClip); p1.priority = 1;
    auto p2 = DefaultPlay(nvClip); p2.priority = 10;
    ca_audio_play(noVirtEng, &p1);
    ca_audio_play(noVirtEng, &p2);
    ca_audio_render_offline(noVirtEng, buf.data(), 512);
    ca_audio_stats_t nvSt{};
    ca_audio_get_stats(noVirtEng, &nvSt);
    Require(nvSt.active_voices == 1 && nvSt.virtual_voices == 0, "Explicit max_virtual_voices=0 was not honored");
    ca_audio_engine_destroy(noVirtEng);

    std::cout << "PASS: TestAdversarialCaauOverflowStreamReclaimAndBusIsolation (265 stream cycles, SPSC saturation, solo wet isolation, virt=0)\n";
}

} // namespace

int main() {
    std::cout << std::unitbuf;
    auto tempDir = std::filesystem::temp_directory_path() / "cascaded-audio-mixer-tests";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestCaauImportPreloadStreamAndErrors(tempDir);
    TestZeroAllocDeClickLimiterAndNanSanitization();
    TestSpatialPanningAttenuationFilterDuckingAndReverb();
    TestVoiceStealingAndVirtualizationCursorAccuracy();
    TestAdversarialCaauOverflowStreamReclaimAndBusIsolation(tempDir);

    std::filesystem::remove_all(tempDir, ec);
    std::cout << "ALL AudioMixerTests PASSED!\n";
    return 0;
}
