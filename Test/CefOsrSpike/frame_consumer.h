#pragma once
// 帧消费者：把 CEF 的 OnAcceleratedPaint 接进 D3D12/Vulkan/D3D11 读回，做采样与统计；
// 也实现 1.1 的句柄形态记录、1.2 的门控红态、5.1 的性能读数（cef-accelerated-osr-spike）。

#include "d3d12_copy.h"
#include "gpu.h"
#include "frame_audit.h"
#include "probe_common.h"
#include "vulkan_copy.h"

#include <memory>
#include <mutex>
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

    void RecordGpuLaunch(std::string vendor, std::string device);
    bool RejectedLaunchDevice() const;
    void PrintSummary();
    void Message(const std::string& text) { if (config_.TracePage()) audit_.Message(text); }
    std::optional<uint32_t> TakeAck() { return audit_.TakeAck(); }
    bool Ended() const { return audit_.Ended(); }
    void SetDeadline(double deadline) { deadline_ = deadline; }
    void Seal(bool finished);

private:
    void Fail(const std::string& message);
    bool VerifySamplePoints(const FramePixels& pixels, uint32_t frameIndex, std::string& error);
    bool Begin(bool cpu);
    void Complete();
    void CopyAccelerated(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight);
    void CopyCpu(const void* buffer, int width, int height);
    void RecordFirstTexture(const TextureDescInfo& info, HANDLE sharedHandle);

    bool ValidateAdapter(HANDLE handle, int openedOn);
    mutable std::mutex launchMutex_;
    std::vector<std::pair<std::string, std::string>> launches_;
    bool rejectedDevice_ = false;
    uint32_t copyAttempts_ = 0;
    Config config_;
    GpuContext& gpu_;
    std::unique_ptr<D3D12Copier> d3d12_;
    std::unique_ptr<VulkanCopier> vulkan_;

    bool done_ = false;
    bool success_ = false;
    std::string error_;
    bool pageLoaded_ = false;
    uint32_t ignoredBeforeLoad_ = 0;
    FrameAudit audit_;
    double deadline_ = 0;
    bool sealed_ = false;
    uint32_t acceleratedCallbacks_ = 0;
    uint32_t cpuPaints_ = 0;
    TextureDescInfo firstTexture_;
    char firstHandleText_[32]{};
    std::vector<double> otherIntervals_, otherCopies_;
    double otherLast_ = 0;
    bool firstTextureRecorded_ = false;
    std::vector<Rgb> firstSampleColors_;

    bool hasCapturedPixels_ = false;
    FramePixels capturedPixels_;
    std::vector<Rgb> capturedSampleColors_;

};

}  // namespace cef_spike
