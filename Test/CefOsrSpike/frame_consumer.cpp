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

FrameConsumer::FrameConsumer(const Config& config, GpuContext& gpu) : config_(config), gpu_(gpu) {
    cacheHandle_ = config_.gate == Gate::CacheHandle;
    compareCapture_ = config_.compareCapture;
}

bool FrameConsumer::Initialize(std::string& error) {
    const double budget = 1000.0 / static_cast<double>(kWindowlessFrameRate);
    Log("[5.1] 帧率锚 windowless_frame_rate=%d，帧间隔预算=%.3f ms；回调间隔 p95 界限=%.3f ms，"
        "回调内「打开+拷贝+等待」p95 界限=%.3f ms；最小样本=%u 帧",
        kWindowlessFrameRate, budget, 2.0 * budget, budget, kMinSamples);
    Log("[5.1] 本次目标帧数=%u", config_.frames);

    if (config_.gate == Gate::NoSharedTexture) {
        Log("[1.1] 门控 no-shared-texture：windowInfo.shared_texture_enabled=0，只应收到 OnPaint（CPU 位图）");
        return true;
    }
    if (config_.gate == Gate::CacheHandle) {
        Log("[1.2] 门控 cache-handle：首帧后复用读回内容，验证帧计数器停滞可被检出");
        return true;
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
        Log("[1.1] backend=info：只记录回调与句柄形态，不做 GPU 拷贝");
    }
    return true;
}

void FrameConsumer::OnPageLoaded() {
    if (pageLoaded_) {
        return;
    }
    pageLoaded_ = true;
    Log("[1.1] 主框架 OnLoadEnd：从此开始计入加速回调/OnPaint 样本（此前忽略 %u 个回调）", ignoredBeforeLoad_);
}

void FrameConsumer::Fail(const std::string& message) {
    error_ = message;
    done_ = true;
    success_ = false;
    Log("[失败] %s", message.c_str());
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
    Log("[1.1] CEF coded_size=%u×%u；纹理落在适配器 #%d（vendor=0x%04X device=0x%04X LUID=%s，%s）",
        info.codedWidth, info.codedHeight, info.adapterIndex, actual.vendorId, actual.deviceId,
        actual.LuidText().c_str(), WideToUtf8(actual.description).c_str());
    Log("[2.1] 引擎适配器 #%d（vendor=0x%04X device=0x%04X LUID=%s，%s）；CEF 实际纹理适配器 #%d LUID=%s；"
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

bool FrameConsumer::VerifyFreshness(const FramePixels& pixels, uint32_t frameIndex, std::string& error) {
    if (config_.page != "test" || config_.staticPage) {
        return true;
    }
    const int barcode = static_cast<int>(DecodeFrameBarcode(pixels));
    barcodeSequence_.push_back(barcode);
    if (firstBarcode_ < 0) {
        firstBarcode_ = barcode;
        previousBarcode_ = barcode;
        lastBarcode_ = barcode;
        Log("[1.2] 首个读回帧计数器=%d（回调序号=%u），条纹与回调开始对账", barcode, frameIndex);
        return true;
    }
    if (barcode < previousBarcode_) {
        char buffer[256] = {};
        std::snprintf(buffer, sizeof(buffer), "第 %u 帧读回帧计数器倒退：%d < 上一帧 %d", frameIndex, barcode,
                      previousBarcode_);
        error = buffer;
        return false;
    }
    if (barcode == previousBarcode_) {
        // 允许极少量重复（CEF 合成节拍与 rAF 相位可能差一拍）；连续 3 帧不前进就是缓存/停滞。
        ++barcodeDuplicates_;
        ++consecutiveBarcodeDuplicates_;
        lastBarcode_ = barcode;
        if (consecutiveBarcodeDuplicates_ >= 3) {
            char buffer[256] = {};
            std::snprintf(buffer, sizeof(buffer),
                          "第 %u 帧起连续 %u 帧读回帧计数器停在 %d —— 帧不再新鲜（缓存帧会被判红）", frameIndex,
                          consecutiveBarcodeDuplicates_, barcode);
            error = buffer;
            return false;
        }
        Log("[1.2] 第 %u 帧帧计数器仍为 %d（允许单拍重复，连续重复=%u）", frameIndex, barcode,
            consecutiveBarcodeDuplicates_);
        return true;
    }
    if (barcode - previousBarcode_ > 5) {
        Log("[1.2] 第 %u 帧帧计数器从 %d 跳到 %d（允许掉帧，不判红）", frameIndex, previousBarcode_, barcode);
    }
    consecutiveBarcodeDuplicates_ = 0;
    previousBarcode_ = barcode;
    lastBarcode_ = barcode;
    return true;
}

void FrameConsumer::OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
                                       uint32_t codedHeight) {
    if (done_) {
        return;
    }
    if (!pageLoaded_) {
        ++ignoredBeforeLoad_;
        if (ignoredBeforeLoad_ == 1) {
            Log("[1.1] 页面加载完成前收到加速回调，按预加载帧忽略（不计入 120 帧样本）");
        }
        return;
    }
    if (config_.gate == Gate::NoSharedTexture) {
        Fail("门控 no-shared-texture 下仍收到 OnAcceleratedPaint：shared_texture_enabled=0 时应只有 OnPaint");
        return;
    }

    ++acceleratedCallbacks_;
    const uint32_t frameIndex = acceleratedCallbacks_ - 1;
    const double now = NowMilliseconds();
    if (lastCallbackTime_ > 0.0) {
        callbackIntervals_.push_back(now - lastCallbackTime_);
    } else {
        firstCallbackTime_ = now;
    }
    lastCallbackTime_ = now;

    if (cacheHandle_) {
        std::string openError;
        if (!cachedPixelsReady_) {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            TextureDescInfo info;
            int adapterIndex = -1;
            if (!gpu_.OpenCefTexture(sharedHandle, texture, info, adapterIndex, openError)) {
                Fail("cache-handle 首帧：" + openError);
                return;
            }
            info.cefFormat = cefFormat;
            info.codedWidth = codedWidth;
            info.codedHeight = codedHeight;
            if (!firstTextureRecorded_) {
                firstTexture_ = info;
                firstSharedTextureHandle_ = sharedHandle;
                firstTextureRecorded_ = true;
                RecordFirstTexture(info, sharedHandle);
            }
            FramePixels pixels;
            if (!gpu_.ReadbackTexture(texture.Get(), pixels, openError)) {
                Fail("cache-handle 首帧读回失败：" + openError);
                return;
            }
            if (!VerifySamplePoints(pixels, frameIndex, openError)) {
                if (!firstPostLoadFrameSettled_) {
                    firstPostLoadFrameSettled_ = true;
                    --acceleratedCallbacks_;
                    Log("[1.1] cache-handle 加载后首帧样本不符（%s），按导航提交的底色帧忽略一次",
                        openError.c_str());
                    return;
                }
                Fail(openError);
                return;
            }
            firstPostLoadFrameSettled_ = true;
            cachedPixels_ = pixels;
            cachedPixelsReady_ = true;
            firstBarcode_ = static_cast<int>(DecodeFrameBarcode(pixels));
            previousBarcode_ = firstBarcode_;
            lastBarcode_ = firstBarcode_;
            Log("[1.2] cache-handle 门控：首帧帧计数器=%d，之后复用这份读回内容", firstBarcode_);
        } else {
            // 故意复用首帧内容：不做任何新的打开/拷贝，模拟「按句柄缓存帧」的错误做法。
            const int barcode = static_cast<int>(DecodeFrameBarcode(cachedPixels_));
            barcodeSequence_.push_back(barcode);
            if (!cacheStagnationDetected_ && barcode == firstBarcode_) {
                cacheStagnationDetected_ = true;
                Log("[红态] 门控 cache-handle 检出帧计数器停滞：第 %u 个回调读回帧计数器仍为 %d（回调序号 %u）",
                    acceleratedCallbacks_, barcode, frameIndex);
            }
            lastBarcode_ = barcode;
        }
        if (acceleratedCallbacks_ >= config_.frames) {
            done_ = true;
            if (cacheStagnationDetected_) {
                success_ = true;
                Log("[1.2] 门控 cache-handle：已检出预期红态（帧计数器停滞），判为通过");
            } else {
                error_ = "门控 cache-handle：未检出帧计数器停滞 —— 缓存帧被当新帧静默接受";
                success_ = false;
                Log("[失败] %s", error_.c_str());
            }
        }
        return;
    }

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
        firstSharedTextureHandle_ = sharedHandle;
        firstTextureRecorded_ = true;
        RecordFirstTexture(info, sharedHandle);
        const AdapterInfo& engine = gpu_.engine_adapter();
        const AdapterInfo& actual = gpu_.adapters()[static_cast<size_t>(adapterIndex)];
        if (actual.luid.HighPart != engine.luid.HighPart || actual.luid.LowPart != engine.luid.LowPart) {
            Fail("适配器不一致：CEF 帧纹理在 #" + std::to_string(adapterIndex) + "（vendor=0x" +
                 HResultString(static_cast<HRESULT>(actual.vendorId)).substr(2) + " device=0x" +
                 HResultString(static_cast<HRESULT>(actual.deviceId)).substr(2) + " LUID=" + actual.LuidText() +
                 "），引擎设备在 #" + std::to_string(gpu_.engine_index()) + "（vendor=0x" +
                 HResultString(static_cast<HRESULT>(engine.vendorId)).substr(2) + " device=0x" +
                 HResultString(static_cast<HRESULT>(engine.deviceId)).substr(2) + " LUID=" + engine.LuidText() +
                 "）—— 停止，不继续出黑图");
            return;
        }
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

    if (config_.backend == Backend::Info) {
        if (acceleratedCallbacks_ >= config_.frames) {
            done_ = true;
            success_ = true;
            Log("[1.1] 已收到 %u 个 OnAcceleratedPaint 回调（目标 %u）", acceleratedCallbacks_, config_.frames);
        }
        return;
    }

    FramePixels pixels;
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
        if (!gpu_.ReadbackTexture(texture.Get(), pixels, opError)) {
            Fail("第 " + std::to_string(frameIndex) + " 帧 D3D11 读回失败：" + opError);
            return;
        }
        pathMilliseconds = 0.0;
    }
    pathDurations_.push_back(pathMilliseconds);

    if (!VerifySamplePoints(pixels, frameIndex, opError)) {
        if (!firstPostLoadFrameSettled_) {
            firstPostLoadFrameSettled_ = true;
            --acceleratedCallbacks_;
            Log("[1.1] 加载后首帧样本不符（%s），按导航提交的底色帧忽略一次，下一帧再校验",
                opError.c_str());
            return;
        }
        ++sampleMismatchFrames_;
        Fail(opError);
        return;
    }
    firstPostLoadFrameSettled_ = true;
    if (!VerifyFreshness(pixels, frameIndex, opError)) {
        Fail(opError);
        return;
    }
    ++validatedFrames_;

    if (acceleratedCallbacks_ == 1) {
        firstSampleColors_.clear();
        for (const SamplePoint& point : kSamplePoints) {
            firstSampleColors_.push_back(SamplePixel(pixels, point.x, point.y));
        }
    }
    if (acceleratedCallbacks_ >= config_.frames) {
        done_ = true;
        success_ = true;
        Log("[5.1] 已收到 %u 个加速回调（目标 %u）；进入读数汇总", acceleratedCallbacks_, config_.frames);
    }
}

void FrameConsumer::OnPaint(const void* buffer, int width, int height) {
    if (done_) {
        return;
    }
    if (!pageLoaded_) {
        ++ignoredBeforeLoad_;
        if (ignoredBeforeLoad_ == 1) {
            Log("[1.1] 页面加载完成前收到 OnPaint，按预加载帧忽略");
        }
        return;
    }
    if (config_.gate != Gate::NoSharedTexture) {
        Fail("加速路径下收到 OnPaint（" + std::to_string(width) + "×" + std::to_string(height) +
             "）：CEF 没有走共享纹理，已回退 CPU 位图；按 spec 不计入加速帧，也不静默接受");
        return;
    }
    if (buffer == nullptr || width <= 0 || height <= 0) {
        Fail("OnPaint 参数非法");
        return;
    }
    const double copyStart = NowMilliseconds();
    FramePixels pixels;
    pixels.width = static_cast<uint32_t>(width);
    pixels.height = static_cast<uint32_t>(height);
    pixels.bgra = true;
    const size_t rowBytes = static_cast<size_t>(width) * 4ull;
    pixels.data.resize(rowBytes * static_cast<size_t>(height));
    std::memcpy(pixels.data.data(), buffer, pixels.data.size());
    const double copyMilliseconds = NowMilliseconds() - copyStart;

    ++cpuPaints_;
    const double now = NowMilliseconds();
    if (lastCpuTime_ > 0.0) {
        cpuIntervals_.push_back(now - lastCpuTime_);
    } else {
        firstCpuTime_ = now;
    }
    lastCpuTime_ = now;
    cpuCopyDurations_.push_back(copyMilliseconds);

    std::string opError;
    if (!VerifySamplePoints(pixels, cpuPaints_ - 1, opError)) {
        if (!firstPostLoadFrameSettled_) {
            firstPostLoadFrameSettled_ = true;
            --cpuPaints_;
            Log("[1.1] 加载后首个 OnPaint 样本不符（%s），按导航提交的底色帧忽略一次，下一帧再校验",
                opError.c_str());
            return;
        }
        ++sampleMismatchFrames_;
        Fail(opError);
        return;
    }
    firstPostLoadFrameSettled_ = true;
    if (cpuPaints_ == 1) {
        firstSampleColors_.clear();
        for (const SamplePoint& point : kSamplePoints) {
            firstSampleColors_.push_back(SamplePixel(pixels, point.x, point.y));
        }
        Log("[1.1] 首个 OnPaint（CPU 位图）：%d×%d，buffer 拷贝 %.3f ms", width, height, copyMilliseconds);
    }
    if (cpuPaints_ >= config_.frames) {
        done_ = true;
        success_ = acceleratedCallbacks_ == 0;
        Log("[1.1] CPU 位图路已收到 %u 帧（目标 %u）；加速回调数=%u", cpuPaints_, config_.frames,
            acceleratedCallbacks_);
        if (acceleratedCallbacks_ != 0) {
            error_ = "门控 no-shared-texture 下仍收到加速回调";
            success_ = false;
            Log("[失败] %s", error_.c_str());
        }
    }
}

void FrameConsumer::PrintSummary() {
    Log("");
    Log("================ 读数汇总 ================");
    Log("[计数] 加速回调=%u  CPU OnPaint=%u  已校验帧=%u  采样不符帧=%u", acceleratedCallbacks_, cpuPaints_,
        validatedFrames_, sampleMismatchFrames_);
    if (firstTextureRecorded_) {
        Log("[1.1] 首帧：format=%d（%s），句柄=%p，纹理=%u×%u format=%d mip=%u array=%u sample=%u misc=0x%08X "
            "NTHANDLE=%s keyedMutex=%s",
            firstTexture_.cefFormat, CefFormatName(firstTexture_.cefFormat), firstSharedTextureHandle_,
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
    if (firstBarcode_ >= 0) {
        Log("[1.2] 帧计数器：首帧=%d 末帧=%d 读回序列长度=%zu 停滞次数=%u", firstBarcode_, lastBarcode_,
            barcodeSequence_.size(), barcodeDuplicates_);
    }

    if (acceleratedCallbacks_ > 0 && config_.gate == Gate::None && !config_.compareCapture &&
        config_.backend != Backend::Info) {
        const double budget = 1000.0 / static_cast<double>(kWindowlessFrameRate);
        const double intervalLimit = 2.0 * budget;
        const double pathLimit = budget;
        const double p95Interval = Percentile(callbackIntervals_, 95.0);
        const double p95Path = Percentile(pathDurations_, 95.0);
        const bool enough = acceleratedCallbacks_ >= kMinSamples;
        const bool intervalOk = p95Interval <= intervalLimit;
        const bool pathOk = p95Path <= pathLimit;
        Log("[5.1] 加速回调间隔 p95=%.3f ms（界限 %.3f ms，%s）", p95Interval, intervalLimit,
            intervalOk ? "达标" : "超界");
        Log("[5.1] 回调内「打开+拷贝+等待」p95=%.3f ms（界限 %.3f ms，%s）", p95Path, pathLimit,
            pathOk ? "达标" : "超界");
        const auto intervalMinMax = std::minmax_element(callbackIntervals_.begin(), callbackIntervals_.end());
        const auto pathMinMax = std::minmax_element(pathDurations_.begin(), pathDurations_.end());
        Log("[5.1] 回调间隔分布：min=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f ms",
            *intervalMinMax.first, Percentile(callbackIntervals_, 50.0), p95Interval,
            Percentile(callbackIntervals_, 99.0), *intervalMinMax.second);
        Log("[5.1] 路径耗时分布：min=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f ms",
            *pathMinMax.first, Percentile(pathDurations_, 50.0), p95Path, Percentile(pathDurations_, 99.0),
            *pathMinMax.second);
        Log("[5.1] 样本数=%u（最小 %u，%s）", acceleratedCallbacks_, kMinSamples, enough ? "达标" : "不足判红");
        const bool performanceOk = enough && intervalOk && pathOk;
        if (config_.gate == Gate::None) {
            success_ = success_ && performanceOk && sampleMismatchFrames_ == 0 && error_.empty();
        }
        if (!performanceOk) {
            Log("[5.1] 判定：性能判据不达标");
        }
    }

    if (cpuPaints_ > 0) {
        const double elapsed = lastCpuTime_ - firstCpuTime_;
        const double fps = elapsed > 0.0 ? static_cast<double>(cpuPaints_ - 1) * 1000.0 / elapsed : 0.0;
        const double p95Copy = Percentile(cpuCopyDurations_, 95.0);
        const auto copyMinMax = std::minmax_element(cpuCopyDurations_.begin(), cpuCopyDurations_.end());
        Log("[5.1] CPU 位图路：帧数=%u 帧率=%.2f fps 单次 buffer 拷贝 p95=%.3f ms（只记录，不设判据；是否实时交 "
            "7.1 用户裁定）",
            cpuPaints_, fps, p95Copy);
        Log("[5.1] CPU 拷贝分布：min=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f ms", *copyMinMax.first,
            Percentile(cpuCopyDurations_, 50.0), p95Copy, Percentile(cpuCopyDurations_, 99.0),
            *copyMinMax.second);
        if (config_.gate == Gate::NoSharedTexture) {
            success_ = success_ && acceleratedCallbacks_ == 0 && cpuPaints_ >= config_.frames && error_.empty();
        }
    }

    if (config_.gate == Gate::CacheHandle) {
        Log("[1.2] 门控 cache-handle：%s", cacheStagnationDetected_ ? "检出帧计数器停滞（预期红态）"
                                                                    : "未检出（红态缺失）");
        success_ = cacheStagnationDetected_;
    }

    if (config_.compareCapture) {
        success_ = hasCapturedPixels_ && error_.empty();
        Log("[6.2] 静态帧捕获：%s", hasCapturedPixels_ ? "成功" : "失败");
    }

    Log("[判定] %s%s%s", success_ ? "通过" : "失败", error_.empty() ? "" : "；原因：", error_.c_str());
    Log("=========================================");
}

}  // namespace cef_spike
