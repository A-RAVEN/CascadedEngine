#pragma once
// 帧消费者：把 CEF 的 OnAcceleratedPaint 接进 D3D12/Vulkan/D3D11 读回，做采样与统计；
// 也实现 1.1 的句柄形态记录、1.2 的门控红态、5.1 的性能读数（cef-accelerated-osr-spike）。

#include "d3d12_copy.h"
#include "gpu.h"
#include "probe_common.h"
#include "vulkan_copy.h"

#include <memory>
#include <string>
#include <vector>

namespace cef_spike {

class FrameConsumer {
public:
    FrameConsumer(const Config& config, GpuContext& gpu);

    bool Initialize(std::string& error);
    void OnPageLoaded();
    void OnAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight);
    void OnPaint(const void* buffer, int width, int height);

    bool done() const { return done_; }
    bool success() const { return success_; }
    const std::string& error() const { return error_; }
    bool has_captured_pixels() const { return hasCapturedPixels_; }
    const FramePixels& captured_pixels() const { return capturedPixels_; }
    const TextureDescInfo& first_texture() const { return firstTexture_; }
    const std::vector<Rgb>& first_sample_colors() const { return firstSampleColors_; }
    const std::vector<Rgb>& captured_sample_colors() const { return capturedSampleColors_; }

    void PrintSummary();

private:
    void Fail(const std::string& message);
    bool VerifySamplePoints(const FramePixels& pixels, uint32_t frameIndex, std::string& error);
    bool VerifyFreshness(const FramePixels& pixels, uint32_t frameIndex, std::string& error);
    void RecordFirstTexture(const TextureDescInfo& info, HANDLE sharedHandle);
    void LogFrameSummary();

    Config config_;
    GpuContext& gpu_;
    std::unique_ptr<D3D12Copier> d3d12_;
    std::unique_ptr<VulkanCopier> vulkan_;

    bool done_ = false;
    bool success_ = false;
    std::string error_;
    bool pageLoaded_ = false;
    uint32_t ignoredBeforeLoad_ = 0;
    // OnLoadEnd 后 CEF 往往先提交一帧「导航底色」（整屏 #0000FF），下一帧才有页面内容。
    // 只允许首帧一次预热：首帧样本不符时跳过；第二帧仍不符就是真缺陷。
    bool firstPostLoadFrameSettled_ = false;

    uint32_t acceleratedCallbacks_ = 0;
    uint32_t cpuPaints_ = 0;
    uint32_t validatedFrames_ = 0;
    uint32_t sampleMismatchFrames_ = 0;
    double lastCallbackTime_ = 0.0;
    double firstCallbackTime_ = 0.0;
    double lastCpuTime_ = 0.0;
    double firstCpuTime_ = 0.0;
    std::vector<double> callbackIntervals_;
    std::vector<double> pathDurations_;
    std::vector<double> cpuIntervals_;
    std::vector<double> cpuCopyDurations_;

    TextureDescInfo firstTexture_;
    HANDLE firstSharedTextureHandle_ = nullptr;
    bool firstTextureRecorded_ = false;
    std::vector<Rgb> firstSampleColors_;

    bool cacheHandle_ = false;
    bool cachedPixelsReady_ = false;
    bool cacheStagnationDetected_ = false;
    FramePixels cachedPixels_;

    bool compareCapture_ = false;
    bool hasCapturedPixels_ = false;
    FramePixels capturedPixels_;
    std::vector<Rgb> capturedSampleColors_;

    int previousBarcode_ = -1;
    int firstBarcode_ = -1;
    int lastBarcode_ = -1;
    uint32_t barcodeDuplicates_ = 0;
    uint32_t consecutiveBarcodeDuplicates_ = 0;
    std::vector<int> barcodeSequence_;
};

}  // namespace cef_spike
