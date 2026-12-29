#pragma once
#include "AudioNativeApi.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace cascaded::audio {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kDenormalGuard = 1.0e-20f;

inline float SanitizeFinite(float v, float fallback = 0.0f) noexcept {
    return std::isfinite(v) ? v : fallback;
}

inline float FlushDenormal(float v) noexcept {
    return (std::fabs(v) < 1.0e-25f) ? 0.0f : v;
}

inline float SoftLimit(float x) noexcept {
    if (!std::isfinite(x)) return 0.0f;
    // Soft knee above 0.85 approaching +/- 1.0 smoothly, strictly bounded in [-1, 1].
    constexpr float kThreshold = 0.85f;
    float ax = std::fabs(x);
    if (ax <= kThreshold) return x;
    float excess = (ax - kThreshold) / (1.0f - kThreshold);
    float shaped = kThreshold + (1.0f - kThreshold) * std::tanh(excess);
    shaped = std::min(shaped, 1.0f);
    return x < 0.0f ? -shaped : shaped;
}

// Power-of-two single-producer single-consumer lock-free ring buffer (zero mutex, zero alloc).
template <typename T, size_t CapacityPow2>
class SpscRing {
    static_assert((CapacityPow2 & (CapacityPow2 - 1)) == 0 && CapacityPow2 >= 2, "Capacity must be power of 2");
public:
    void Reset() noexcept {
        m_Head.store(0, std::memory_order_relaxed);
        m_Tail.store(0, std::memory_order_relaxed);
    }

    bool TryPush(const T& item) noexcept {
        size_t head = m_Head.load(std::memory_order_relaxed);
        size_t next = (head + 1) & kMask;
        if (next == m_Tail.load(std::memory_order_acquire)) return false;
        m_Storage[head] = item;
        m_Head.store(next, std::memory_order_release);
        return true;
    }

    bool TryPop(T& out) noexcept {
        size_t tail = m_Tail.load(std::memory_order_relaxed);
        if (tail == m_Head.load(std::memory_order_acquire)) return false;
        out = m_Storage[tail];
        m_Tail.store((tail + 1) & kMask, std::memory_order_release);
        return true;
    }

    size_t AvailableToRead() const noexcept {
        size_t head = m_Head.load(std::memory_order_acquire);
        size_t tail = m_Tail.load(std::memory_order_relaxed);
        return (head - tail) & kMask;
    }

    size_t AvailableToWrite() const noexcept {
        size_t head = m_Head.load(std::memory_order_relaxed);
        size_t tail = m_Tail.load(std::memory_order_acquire);
        return (tail - head - 1) & kMask;
    }

private:
    static constexpr size_t kMask = CapacityPow2 - 1;
    std::array<T, CapacityPow2> m_Storage{};
    alignas(64) std::atomic<size_t> m_Head{0};
    alignas(64) std::atomic<size_t> m_Tail{0};
};

// Linear ramp smoother for click-free gain/pan/pitch/pause transitions.
struct SmoothedFloat {
    float current = 0.0f;
    float target = 0.0f;
    float step = 0.0f;
    uint32_t remaining = 0;

    void Snap(float value) noexcept {
        value = SanitizeFinite(value, 0.0f);
        current = value;
        target = value;
        step = 0.0f;
        remaining = 0;
    }

    void SetTarget(float newTarget, uint32_t rampSamples) noexcept {
        newTarget = SanitizeFinite(newTarget, current);
        if (rampSamples == 0 || std::fabs(newTarget - current) < 1.0e-6f) {
            Snap(newTarget);
            return;
        }
        target = newTarget;
        remaining = rampSamples;
        step = (target - current) / static_cast<float>(rampSamples);
    }

    float Next() noexcept {
        if (remaining > 0) {
            current += step;
            --remaining;
            if (remaining == 0) current = target;
        }
        return current;
    }

    bool IsSettled() const noexcept { return remaining == 0; }
};

// 2nd-order RBJ biquad filter (stereo Direct Form II Transposed, zero alloc).
struct StereoBiquad {
    int32_t type = CA_AUDIO_FILTER_NONE;
    float cutoffHz = 20000.0f;
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1L = 0.0f, z2L = 0.0f;
    float z1R = 0.0f, z2R = 0.0f;

    void ResetState() noexcept {
        z1L = z2L = z1R = z2R = 0.0f;
    }

    void Configure(int32_t filterType, float cutoff, float sampleRate, float q = 0.70710678f) noexcept {
        cutoff = std::clamp(SanitizeFinite(cutoff, 20000.0f), 40.0f, sampleRate * 0.45f);
        if (filterType == type && std::fabs(cutoff - cutoffHz) < 1.0f) return;
        type = filterType;
        cutoffHz = cutoff;
        if (type == CA_AUDIO_FILTER_NONE) {
            b0 = 1.0f; b1 = b2 = a1 = a2 = 0.0f;
            return;
        }
        float w0 = kTwoPi * cutoff / sampleRate;
        float cosW0 = std::cos(w0);
        float sinW0 = std::sin(w0);
        float alpha = sinW0 / (2.0f * q);
        float a0 = 1.0f + alpha;
        float invA0 = 1.0f / a0;
        if (type == CA_AUDIO_FILTER_LOWPASS) {
            b0 = ((1.0f - cosW0) * 0.5f) * invA0;
            b1 = (1.0f - cosW0) * invA0;
            b2 = b0;
        } else {
            b0 = ((1.0f + cosW0) * 0.5f) * invA0;
            b1 = -(1.0f + cosW0) * invA0;
            b2 = b0;
        }
        a1 = (-2.0f * cosW0) * invA0;
        a2 = (1.0f - alpha) * invA0;
    }

    void ProcessSample(float& l, float& r) noexcept {
        if (type == CA_AUDIO_FILTER_NONE) return;
        float outL = b0 * l + z1L;
        z1L = FlushDenormal(b1 * l - a1 * outL + z2L);
        z2L = FlushDenormal(b2 * l - a2 * outL);
        float outR = b0 * r + z1R;
        z1R = FlushDenormal(b1 * r - a1 * outR + z2R);
        z2R = FlushDenormal(b2 * r - a2 * outR);
        l = outL;
        r = outR;
    }
};

// Lightweight preallocated Freeverb-style stereo reverb (zero heap alloc on RT thread).
class FreeverbStereo {
public:
    static constexpr int kNumCombs = 4;
    static constexpr int kNumAllpass = 2;
    static constexpr int kMaxCombLen = 2048;
    static constexpr int kMaxAllpassLen = 768;

    void Initialize(float sampleRate) noexcept {
        float scale = sampleRate / 44100.0f;
        static constexpr int kBaseComb[kNumCombs] = { 1116, 1277, 1422, 1617 };
        static constexpr int kBaseAllpass[kNumAllpass] = { 556, 441 };
        static constexpr int kStereoSpread = 23;
        for (int i = 0; i < kNumCombs; ++i) {
            m_CombLenL[i] = std::clamp(static_cast<int>(kBaseComb[i] * scale), 32, kMaxCombLen - 1);
            m_CombLenR[i] = std::clamp(static_cast<int>((kBaseComb[i] + kStereoSpread) * scale), 32, kMaxCombLen - 1);
            m_CombIdxL[i] = m_CombIdxR[i] = 0;
            m_CombDampL[i] = m_CombDampR[i] = 0.0f;
            m_CombBufL[i].fill(0.0f);
            m_CombBufR[i].fill(0.0f);
        }
        for (int i = 0; i < kNumAllpass; ++i) {
            m_ApLenL[i] = std::clamp(static_cast<int>(kBaseAllpass[i] * scale), 16, kMaxAllpassLen - 1);
            m_ApLenR[i] = std::clamp(static_cast<int>((kBaseAllpass[i] + kStereoSpread) * scale), 16, kMaxAllpassLen - 1);
            m_ApIdxL[i] = m_ApIdxR[i] = 0;
            m_ApBufL[i].fill(0.0f);
            m_ApBufR[i].fill(0.0f);
        }
    }

    void ProcessBlock(float* bufL, float* bufR, uint32_t frames) noexcept {
        constexpr float kFeedback = 0.78f;
        constexpr float kDamp = 0.25f;
        constexpr float kDampInv = 1.0f - kDamp;
        constexpr float kInputGain = 0.15f;
        for (uint32_t n = 0; n < frames; ++n) {
            float in = (bufL[n] + bufR[n]) * kInputGain;
            float outL = 0.0f;
            float outR = 0.0f;
            for (int i = 0; i < kNumCombs; ++i) {
                float yL = m_CombBufL[i][m_CombIdxL[i]];
                m_CombDampL[i] = FlushDenormal(yL * kDampInv + m_CombDampL[i] * kDamp);
                m_CombBufL[i][m_CombIdxL[i]] = FlushDenormal(in + m_CombDampL[i] * kFeedback);
                if (++m_CombIdxL[i] >= m_CombLenL[i]) m_CombIdxL[i] = 0;
                outL += yL;

                float yR = m_CombBufR[i][m_CombIdxR[i]];
                m_CombDampR[i] = FlushDenormal(yR * kDampInv + m_CombDampR[i] * kDamp);
                m_CombBufR[i][m_CombIdxR[i]] = FlushDenormal(in + m_CombDampR[i] * kFeedback);
                if (++m_CombIdxR[i] >= m_CombLenR[i]) m_CombIdxR[i] = 0;
                outR += yR;
            }
            for (int i = 0; i < kNumAllpass; ++i) {
                float bL = m_ApBufL[i][m_ApIdxL[i]];
                float vL = outL + bL * 0.5f;
                m_ApBufL[i][m_ApIdxL[i]] = FlushDenormal(vL);
                outL = bL - outL;
                if (++m_ApIdxL[i] >= m_ApLenL[i]) m_ApIdxL[i] = 0;

                float bR = m_ApBufR[i][m_ApIdxR[i]];
                float vR = outR + bR * 0.5f;
                m_ApBufR[i][m_ApIdxR[i]] = FlushDenormal(vR);
                outR = bR - outR;
                if (++m_ApIdxR[i] >= m_ApLenR[i]) m_ApIdxR[i] = 0;
            }
            bufL[n] = outL;
            bufR[n] = outR;
        }
    }

private:
    std::array<std::array<float, kMaxCombLen>, kNumCombs> m_CombBufL{};
    std::array<std::array<float, kMaxCombLen>, kNumCombs> m_CombBufR{};
    std::array<int, kNumCombs> m_CombLenL{}, m_CombLenR{}, m_CombIdxL{}, m_CombIdxR{};
    std::array<float, kNumCombs> m_CombDampL{}, m_CombDampR{};
    std::array<std::array<float, kMaxAllpassLen>, kNumAllpass> m_ApBufL{};
    std::array<std::array<float, kMaxAllpassLen>, kNumAllpass> m_ApBufR{};
    std::array<int, kNumAllpass> m_ApLenL{}, m_ApLenR{}, m_ApIdxL{}, m_ApIdxR{};
};

// Extensible 3D spatializer strategy interface (allows plugging HRTF / Steam Audio later).
struct SpatialOutput {
    float leftGain = 1.0f;
    float rightGain = 1.0f;
    float distanceGain = 1.0f;
    float lowpassCutoffHz = 20000.0f;
    bool beyondMaxDistance = false;
};

class ISpatializer {
public:
    virtual ~ISpatializer() = default;
    virtual SpatialOutput Evaluate(
        const ca_audio_listener_t& listener,
        float sx, float sy, float sz,
        float minDist, float maxDist,
        int32_t attenuation,
        float occlusion) const noexcept = 0;
};

// Right-handed Y-up stereo equal-power spatializer (matches Packages/Math3D conventions).
class StereoPannerSpatializer final : public ISpatializer {
public:
    SpatialOutput Evaluate(
        const ca_audio_listener_t& listener,
        float sx, float sy, float sz,
        float minDist, float maxDist,
        int32_t attenuation,
        float occlusion) const noexcept override {
        SpatialOutput out{};
        minDist = std::max(0.05f, SanitizeFinite(minDist, 1.0f));
        maxDist = std::max(minDist + 0.05f, SanitizeFinite(maxDist, 50.0f));
        occlusion = std::clamp(SanitizeFinite(occlusion, 0.0f), 0.0f, 1.0f);

        float dx = SanitizeFinite(sx) - SanitizeFinite(listener.pos_x);
        float dy = SanitizeFinite(sy) - SanitizeFinite(listener.pos_y);
        float dz = SanitizeFinite(sz) - SanitizeFinite(listener.pos_z);
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        if (dist >= maxDist) {
            out.beyondMaxDistance = true;
            out.distanceGain = 0.0f;
            out.leftGain = 0.0f;
            out.rightGain = 0.0f;
            return out;
        }

        float distGain = 1.0f;
        if (dist > minDist) {
            if (attenuation == CA_AUDIO_ATTEN_LINEAR) {
                distGain = 1.0f - (dist - minDist) / (maxDist - minDist);
            } else if (attenuation == CA_AUDIO_ATTEN_LOGARITHMIC) {
                float denom = std::log(maxDist / minDist);
                distGain = denom > 1.0e-5f ? (1.0f - std::log(dist / minDist) / denom) : 1.0f;
            } else {
                // Inverse distance with smooth fade-out to zero at maxDist.
                float inv = minDist / dist;
                float edgeFade = 1.0f - std::pow((dist - minDist) / (maxDist - minDist), 4.0f);
                distGain = inv * std::clamp(edgeFade, 0.0f, 1.0f);
            }
        }
        distGain = std::clamp(distGain, 0.0f, 1.0f);

        // Compute listener right vector in right-handed Y-up: right = normalize(cross(forward, up)).
        float fx = SanitizeFinite(listener.fwd_x, 0.0f);
        float fy = SanitizeFinite(listener.fwd_y, 0.0f);
        float fz = SanitizeFinite(listener.fwd_z, -1.0f);
        float ux = SanitizeFinite(listener.up_x, 0.0f);
        float uy = SanitizeFinite(listener.up_y, 1.0f);
        float uz = SanitizeFinite(listener.up_z, 0.0f);
        float rx = fy * uz - fz * uy;
        float ry = fz * ux - fx * uz;
        float rz = fx * uy - fy * ux;
        float rLen = std::sqrt(rx * rx + ry * ry + rz * rz);
        if (rLen < 1.0e-5f) { rx = 1.0f; ry = 0.0f; rz = 0.0f; }
        else { rx /= rLen; ry /= rLen; rz /= rLen; }

        float pan = 0.0f; // -1 left .. +1 right
        if (dist > 1.0e-4f) {
            float dirX = dx / dist, dirY = dy / dist, dirZ = dz / dist;
            pan = std::clamp(dirX * rx + dirY * ry + dirZ * rz, -1.0f, 1.0f);
        }

        // Equal-power stereo panning law: angle in [0, pi/2]
        float angle = (pan * 0.5f + 0.5f) * (kPi * 0.5f);
        float occGain = 1.0f - 0.55f * occlusion;
        out.distanceGain = distGain * occGain;
        out.leftGain = out.distanceGain * std::cos(angle);
        out.rightGain = out.distanceGain * std::sin(angle);
        // Occlusion smoothly sweeps low-pass cutoff from 20 kHz down to 600 Hz.
        out.lowpassCutoffHz = 20000.0f * std::pow(600.0f / 20000.0f, occlusion);
        return out;
    }
};

} // namespace cascaded::audio
