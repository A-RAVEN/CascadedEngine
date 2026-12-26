#include "frame_consumer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace cef_spike {

namespace {

const char* CefFormatName(int format) {
    switch (format) {
        case 0: return "CEF_COLOR_TYPE_RGBA_8888";
        case 1: return "CEF_COLOR_TYPE_BGRA_8888";
        default: return "CEF_COLOR_TYPE_<未知>";
    }
}

std::string RgbText(const Rgb& color) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "(%u,%u,%u)", static_cast<unsigned>(color.r),
                  static_cast<unsigned>(color.g), static_cast<unsigned>(color.b));
    return buffer;
}

}  // namespace

FrameConsumer::FrameConsumer(const Config& config, GpuContext& gpu) : config_(config), gpu_(gpu), audit_(config_) {}

bool FrameConsumer::Initialize(std::string& error) {
    const double budget = 1000.0 / static_cast<double>(kWindowlessFrameRate);
    Log("[5.1] 帧率锚 windowless_frame_rate=%d，帧间隔预算=%.3f ms；回调间隔 p95 界限=%.3f ms，"
        "回调内「打开+拷贝+等待」p95 界限=%.3f ms；最小样本=%u 帧",
        kWindowlessFrameRate, budget, 2.0 * budget, budget, kMinSamples);
    Log("[5.1] 本次目标帧数=%u", config_.frames);
    if (config_.TracePage())
        Log("PATH backend=%s strategy=%s mode=%s", config_.gate == Gate::NoSharedTexture ? "cpu" :
            (config_.backend == Backend::Info ? "d3d11" : config_.backend == Backend::Vulkan ? "vulkan" : "d3d12"),
            config_.backend != Backend::Vulkan || config_.gate == Gate::NoSharedTexture ? "n/a" :
            (config_.vulkanStrategy == VulkanStrategy::Pooled ? "pooled" : "reopen"),
            config_.controlled ? "controlled" : "continuous");

    if (config_.gate == Gate::NoSharedTexture) {
        Log("[1.1] 门控 no-shared-texture：windowInfo.shared_texture_enabled=0，只应收到 OnPaint（CPU 位图）");
        return true;
    }
    if (config_.gate == Gate::CacheHandle) {
        Log("[1.2] 门控 cache-handle：复用首帧副本，每次保留真实源与目标读回");
    }
    if (config_.compareCapture) {
        Log("[6.2] 静态帧捕获模式：等待 1 个加速回调后做 D3D11 读回");
        return true;
    }
    if (config_.backend == Backend::D3D12) {
        d3d12_ = std::make_unique<D3D12Copier>();
        if (!d3d12_->Initialize(gpu_.d3d12_device(), error)) {
            return false;
        }
    } else if (config_.backend == Backend::Vulkan) {
        vulkan_ = std::make_unique<VulkanCopier>();
        if (!vulkan_->Initialize(gpu_.engine_adapter(), error)) {
            return false;
        }
    } else {
        if (config_.TracePage()) Log("[1.1] backend=info + cache-handle：D3D11 实际读回对照");
        else Log("[1.1] backend=info：只记录回调与句柄形态，不做 GPU 拷贝");
    }
    return true;
}

void FrameConsumer::OnPageLoaded() {
    if (pageLoaded_) {
        return;
    }
    pageLoaded_ = true;
    Log("[1.1] 主框架加载完成，动态观测窗口以 OSR ready 为准");
}

void FrameConsumer::Fail(const std::string& message) {
    error_ = message;
    done_ = true;
    success_ = false;
    Log("[失败] %s", message.c_str());
}

void FrameConsumer::RecordGpuLaunch(std::string vendor, std::string device) {
    std::lock_guard lock(launchMutex_);
    Log("GPU_CHILD index=%zu type=gpu-process vendor=%s device=%s", launches_.size(), vendor.c_str(), device.c_str());
    launches_.emplace_back(std::move(vendor), std::move(device));
}

bool FrameConsumer::ValidateAdapter(HANDLE handle, int openedOn) {
    auto const& engine = gpu_.engine_adapter();
    std::string error;
    auto owner = gpu_.SharedOwner(handle, error);
    if (!owner) {
        Fail(error);
        return false;
    }
    Log("GPU_OWNER vendor=%u device=%u luid=%s engineVendor=%u engineDevice=%u engineLuid=%s",
        owner->vendorId, owner->deviceId, owner->LuidText().c_str(),
        engine.vendorId, engine.deviceId, engine.LuidText().c_str());
    if (openedOn != gpu_.engine_index() || owner->luid.LowPart != engine.luid.LowPart ||
        owner->luid.HighPart != engine.luid.HighPart || owner->vendorId != engine.vendorId ||
        owner->deviceId != engine.deviceId) {
        Fail("CEF resource owner or opening adapter differs from engine");
        return false;
    }
    std::lock_guard lock(launchMutex_);
    if (launches_.size() != 1) {
        Fail("unknown or ambiguous GPU process launch");
        return false;
    }
    auto const& [vendor, device] = launches_.front();
    if (vendor != std::to_string(owner->vendorId) || device.empty()) {
        Fail("GPU launch vendor mismatch or missing device");
        return false;
    }
    if (device != std::to_string(owner->deviceId)) {
        rejectedDevice_ = true;
        Fail("GPU launch device mismatch: requested=" + device + " owner=" + std::to_string(owner->deviceId));
        return false;
    }
    return true;
}

bool FrameConsumer::RejectedLaunchDevice() const {
    std::lock_guard lock(launchMutex_);
    return rejectedDevice_ && acceleratedCallbacks_ == 1 && cpuPaints_ == 0 && copyAttempts_ == 0 &&
           launches_.size() == 1 && launches_.front().second == std::to_string(config_.gpuDeviceId);
}

void FrameConsumer::RecordFirstTexture(const TextureDescInfo& info, HANDLE sharedHandle) {
    const AdapterInfo& engine = gpu_.engine_adapter();
    const AdapterInfo& actual = gpu_.adapters()[static_cast<size_t>(info.adapterIndex)];
    Log("[1.1] 首帧加速回调：format=%d（%s）", info.cefFormat, CefFormatName(info.cefFormat));
    Log("[1.1] shared_texture_handle=%p", sharedHandle);
    Log("[1.1] ID3D11Texture2D::GetDesc()：width=%u height=%u format=%d mipLevels=%u arraySize=%u "
        "sampleCount=%u miscFlags=0x%08X",
        info.width, info.height, info.dxgiFormat, info.mipLevels, info.arraySize, info.sampleCount, info.miscFlags);
    Log("[1.1] MISC_SHARED_NTHANDLE=%s", info.sharedNtHandle ? "已置位" : "未置位");
    Log("[1.1] QueryInterface(IDXGIKeyedMutex)：%s（HRESULT=%s）", info.keyedMutex ? "非空" : "空",
        HResultString(info.keyedMutexHr).c_str());
    Log("[1.1] CEF coded_size=%u×%u；纹理打开设备为适配器 #%d（vendor=0x%04X device=0x%04X LUID=%s，%s）",
        info.codedWidth, info.codedHeight, info.adapterIndex, actual.vendorId, actual.deviceId,
        actual.LuidText().c_str(), WideToUtf8(actual.description).c_str());
    Log("[2.1] 引擎适配器 #%d（vendor=0x%04X device=0x%04X LUID=%s，%s）；CEF 纹理打开设备 #%d LUID=%s；"
        "两侧 %s",
        gpu_.engine_index(), engine.vendorId, engine.deviceId, engine.LuidText().c_str(),
        WideToUtf8(engine.description).c_str(), info.adapterIndex, actual.LuidText().c_str(),
        (actual.luid.HighPart == engine.luid.HighPart && actual.luid.LowPart == engine.luid.LowPart) ? "相等"
                                                                                                      : "不等");
}

bool FrameConsumer::VerifySamplePoints(const FramePixels& pixels, uint32_t frameIndex, std::string& error) {
    if (config_.page != "test") {
        return true;
    }
    for (const SamplePoint& point : kSamplePoints) {
        const Rgb actual = SamplePixel(pixels, point.x, point.y);
        if (actual.r != point.r || actual.g != point.g || actual.b != point.b) {
            char buffer[256] = {};
            std::snprintf(buffer, sizeof(buffer),
                          "第 %u 帧采样点「%s」(%d,%d) 不符：期望 (%u,%u,%u)，实际 (%u,%u,%u)", frameIndex,
                          point.name, point.x, point.y, static_cast<unsigned>(point.r),
                          static_cast<unsigned>(point.g), static_cast<unsigned>(point.b),
                          static_cast<unsigned>(actual.r), static_cast<unsigned>(actual.g),
                          static_cast<unsigned>(actual.b));
            std::string actuals;
            for (const SamplePoint& p : kSamplePoints) {
                if (!actuals.empty()) {
                    actuals += "；";
                }
                actuals += std::string(p.name) + "=" + RgbText(SamplePixel(pixels, p.x, p.y));
            }
            error = std::string(buffer) + "；本帧五点实际=" + actuals;
            return false;
        }
    }
    return true;
}

void FrameConsumer::Seal(bool finished) {
    sealed_ = true;
    if (!finished && error_.empty()) Fail("测量超时，已封存实际回调");
}

bool FrameConsumer::Begin(bool cpu) {
    double now = NowMilliseconds();
    if (!done_ && deadline_ > 0 && now >= deadline_) Seal(false);
    if (config_.TracePage()) {
        if (!audit_.Begin(cpu, sealed_ || done_, now)) return false;
    } else {
        if (done_ || sealed_) return false;
        if (!pageLoaded_) {
            ++ignoredBeforeLoad_;
            return false;
        }
    }
    if (!config_.TracePage()) {
        if (otherLast_ > 0) otherIntervals_.push_back(now - otherLast_);
        otherLast_ = now;
    }
    ++(cpu ? cpuPaints_ : acceleratedCallbacks_);
    return true;
}

void FrameConsumer::Complete() {
    if (!done_ && (config_.controlled ? audit_.TicketsComplete() : acceleratedCallbacks_ + cpuPaints_ >= config_.frames)) {
        done_ = true;
        success_ = error_.empty();
    }
    if (config_.TracePage()) audit_.Returned();
}

void FrameConsumer::OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
                                       uint32_t codedHeight) {
    if (!Begin(false)) return;
    CopyAccelerated(cefFormat, sharedHandle, codedWidth, codedHeight);
    Complete();
}

void FrameConsumer::CopyAccelerated(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
                                    uint32_t codedHeight) {
    if (config_.gate == Gate::NoSharedTexture) {
        Fail("门控 no-shared-texture 下仍收到 OnAcceleratedPaint");
        return;
    }
    const uint32_t frameIndex = acceleratedCallbacks_ - 1;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    TextureDescInfo info;
    int adapterIndex = -1;
    std::string opError;
    if (!gpu_.OpenCefTexture(sharedHandle, texture, info, adapterIndex, opError)) {
        Fail("第 " + std::to_string(frameIndex) + " 帧打开 CEF 纹理失败：" + opError);
        return;
    }
    info.cefFormat = cefFormat;
    info.codedWidth = codedWidth;
    info.codedHeight = codedHeight;

    if (!firstTextureRecorded_) {
        firstTexture_ = info;
        std::snprintf(firstHandleText_, sizeof(firstHandleText_), "%p", sharedHandle);
        firstTextureRecorded_ = true;
        RecordFirstTexture(info, sharedHandle);
        if (!ValidateAdapter(sharedHandle, adapterIndex)) return;
    }

    if (info.width != kWidth || info.height != kHeight) {
        Fail("第 " + std::to_string(frameIndex) + " 帧纹理尺寸 " + std::to_string(info.width) + "×" +
             std::to_string(info.height) + " 与测试页 " + std::to_string(kWidth) + "×" + std::to_string(kHeight) +
             " 不符");
        return;
    }
    if (!D3D12Copier::ValidateD3D11Desc(info, opError)) {
        Fail("第 " + std::to_string(frameIndex) + " 帧拷前校验拒绝：" + opError);
        return;
    }

    if (config_.compareCapture) {
        FramePixels pixels;
        if (!gpu_.ReadbackTexture(texture.Get(), pixels, opError)) {
            Fail("6.2 静态帧 D3D11 读回失败：" + opError);
            return;
        }
        if (!VerifySamplePoints(pixels, frameIndex, opError)) {
            Fail(opError);
            return;
        }
        capturedPixels_ = pixels;
        hasCapturedPixels_ = true;
        capturedSampleColors_.clear();
        firstSampleColors_.clear();
        for (const SamplePoint& point : kSamplePoints) {
            capturedSampleColors_.push_back(SamplePixel(pixels, point.x, point.y));
        }
        done_ = true;
        success_ = true;
        Log("[6.2] CEF 静态帧捕获完成：%u×%u", pixels.width, pixels.height);
        return;
    }

    if (config_.backend == Backend::Info && !config_.TracePage()) return;

    FramePixels pixels;
    ++copyAttempts_;
    double pathMilliseconds = 0.0;
    if (d3d12_ != nullptr) {
        if (!d3d12_->CopyFrame(sharedHandle, info, frameIndex, pixels, pathMilliseconds, opError)) {
            Fail(opError);
            return;
        }
    } else if (vulkan_ != nullptr) {
        const bool pooled = config_.vulkanStrategy == VulkanStrategy::Pooled;
        if (!vulkan_->CopyFrame(sharedHandle, info, frameIndex, pooled, pixels, pathMilliseconds, opError)) {
            Fail(opError);
            return;
        }
    } else {
        const double start = NowMilliseconds();
        if (!gpu_.ReadbackTexture(texture.Get(), pixels, opError)) {
            Fail("第 " + std::to_string(frameIndex) + " 帧 D3D11 读回失败：" + opError);
            return;
        }
        pathMilliseconds = NowMilliseconds() - start;
    }
    if (config_.TracePage()) {
        audit_.Copied(pathMilliseconds);
        // Only after the timed backend copy. This second read has a different
        // consumer and never replaces the tested destination or leaves the callback.
        double start = NowMilliseconds();
        FramePixels source;
        if (!gpu_.ReadbackTexture(texture.Get(), source, opError)) {
            Fail("第 " + std::to_string(frameIndex) + " 帧原源读取失败：" + opError);
            return;
        }
        audit_.Observe(source, pixels, start);
    } else {
        otherCopies_.push_back(pathMilliseconds);
        if (!VerifySamplePoints(pixels, frameIndex, opError)) Fail(opError);
    }
    if (frameIndex == 0) {
        for (const auto& point : kSamplePoints) firstSampleColors_.push_back(SamplePixel(pixels, point.x, point.y));
    }
}

void FrameConsumer::OnPaint(const void* buffer, int width, int height) {
    if (!Begin(true)) return;
    CopyCpu(buffer, width, height);
    Complete();
}

void FrameConsumer::CopyCpu(const void* buffer, int width, int height) {
    if (config_.gate != Gate::NoSharedTexture) {
        Fail("加速路径收到 OnPaint，已回退 CPU 位图");
        return;
    }
    if (buffer == nullptr || width != int(kWidth) || height != int(kHeight)) {
        Fail("OnPaint 参数非法");
        return;
    }
    const double start = NowMilliseconds();
    FramePixels pixels;
    pixels.width = uint32_t(width);
    pixels.height = uint32_t(height);
    pixels.data.resize(size_t(width) * height * 4);
    std::memcpy(pixels.data.data(), buffer, pixels.data.size());
    const double copied = NowMilliseconds() - start;
    if (config_.TracePage()) {
        audit_.Copied(copied);
        double referenceStart = NowMilliseconds();
        FramePixels source;
        source.width = pixels.width;
        source.height = pixels.height;
        auto begin = static_cast<const uint8_t*>(buffer);
        source.data.assign(begin, begin + pixels.data.size());
        audit_.Observe(source, pixels, referenceStart);
    } else {
        otherCopies_.push_back(copied);
        std::string detail;
        if (!VerifySamplePoints(pixels, cpuPaints_ - 1, detail)) Fail(detail);
    }
}

void FrameConsumer::PrintSummary() {
    Log("");
    Log("================ 读数汇总 ================");
    Log("TARGET attempts=%u", copyAttempts_);
    Log("[计数] 加速回调=%u CPU OnPaint=%u", acceleratedCallbacks_, cpuPaints_);
    if (firstTextureRecorded_) {
        Log("[1.1] 首帧：format=%d（%s），句柄=%s，纹理=%u×%u format=%d mip=%u array=%u sample=%u misc=0x%08X "
            "NTHANDLE=%s keyedMutex=%s",
            firstTexture_.cefFormat, CefFormatName(firstTexture_.cefFormat), firstHandleText_,
            firstTexture_.width, firstTexture_.height, firstTexture_.dxgiFormat, firstTexture_.mipLevels,
            firstTexture_.arraySize, firstTexture_.sampleCount, firstTexture_.miscFlags,
            firstTexture_.sharedNtHandle ? "是" : "否", firstTexture_.keyedMutex ? "非空" : "空");
    }
    if (!firstSampleColors_.empty()) {
        std::string text;
        for (size_t i = 0; i < firstSampleColors_.size(); ++i) {
            if (!text.empty()) {
                text += "；";
            }
            text += std::string(kSamplePoints[i].name) + "=" + RgbText(firstSampleColors_[i]);
        }
        Log("[采样] 首帧 5 点：%s", text.c_str());
    }
    if (config_.TracePage()) {
        success_ = audit_.Report(success_, error_);
    } else if (!otherCopies_.empty()) {
        const double interval = Percentile(otherIntervals_, 95);
        const double copy = Percentile(otherCopies_, 95);
        Log("NON-DYNAMIC copies=%zu intervals=%zu intervalP95=%.9f copyP95=%.9f", otherCopies_.size(),
            otherIntervals_.size(), otherIntervals_.empty() ? -1.0 : interval, copy);
        if (config_.gate == Gate::None && config_.backend != Backend::Info)
            success_ &= otherCopies_.size() >= kMinSamples && interval <= 2000.0 / kWindowlessFrameRate &&
                        copy <= 1000.0 / kWindowlessFrameRate;
    }
    if (config_.compareCapture) {
        success_ = hasCapturedPixels_ && error_.empty();
        Log("[6.2] 静态帧捕获：%s", hasCapturedPixels_ ? "成功" : "失败");
    }

    Log("[判定] %s%s%s", success_ ? "通过" : "失败", error_.empty() ? "" : "；原因：", error_.c_str());
    Log("=========================================");
}

}  // namespace cef_spike
