#include "d3d12_copy.h"

#include <cstring>
#include <vector>

namespace cef_spike {

namespace {

D3D12_RESOURCE_BARRIER MakeTransition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                      D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

bool IsSupportedFormat(DXGI_FORMAT format) {
    return format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM;
}

void AppendFailure(std::vector<std::string>& failures, const std::string& text) {
    failures.push_back(text);
}

std::string JoinFailures(const std::vector<std::string>& failures) {
    std::string result;
    for (const std::string& failure : failures) {
        if (!result.empty()) {
            result += "；";
        }
        result += failure;
    }
    return result;
}

}  // namespace

D3D12Copier::~D3D12Copier() {
    if (fenceEvent_ != nullptr) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }
    // 队列/分配器/命令列表/资源由 ComPtr 释放；析构时设备仍由 GpuContext 持有。
}

bool D3D12Copier::ValidateD3D11Desc(const TextureDescInfo& info, std::string& error) {
    std::vector<std::string> failures;
    if (info.width == 0 || info.height == 0) {
        AppendFailure(failures, "尺寸为 0（宽 " + std::to_string(info.width) + "、高 " +
                                    std::to_string(info.height) + "）");
    }
    if (info.codedWidth != 0 && info.width != info.codedWidth) {
        AppendFailure(failures, "宽度 " + std::to_string(info.width) + " 与 CEF coded_size.width " +
                                    std::to_string(info.codedWidth) + " 不符");
    }
    if (info.codedHeight != 0 && info.height != info.codedHeight) {
        AppendFailure(failures, "高度 " + std::to_string(info.height) + " 与 CEF coded_size.height " +
                                    std::to_string(info.codedHeight) + " 不符");
    }
    if (!IsSupportedFormat(static_cast<DXGI_FORMAT>(info.dxgiFormat))) {
        AppendFailure(failures, "格式不是 B8G8R8A8_UNORM/R8G8B8A8_UNORM（实际 DXGI_FORMAT=" +
                                    std::to_string(info.dxgiFormat) + "）");
    }
    if (info.mipLevels != 1) {
        AppendFailure(failures, "MipLevels=" + std::to_string(info.mipLevels) + "（要求 1）");
    }
    if (info.arraySize != 1) {
        AppendFailure(failures, "ArraySize=" + std::to_string(info.arraySize) + "（要求 1）");
    }
    if (info.sampleCount != 1) {
        AppendFailure(failures, "SampleDesc.Count=" + std::to_string(info.sampleCount) + "（要求 1）");
    }
    error = JoinFailures(failures);
    return failures.empty();
}

bool D3D12Copier::Initialize(ID3D12Device* device, std::string& error) {
    if (device == nullptr) {
        error = "D3D12Copier：设备为空";
        return false;
    }
    device_ = device;

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    HRESULT hr = device_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue_));
    if (FAILED(hr) || queue_ == nullptr) {
        error = "D3D12Copier：CreateCommandQueue 失败：" + HResultString(hr);
        return false;
    }
    hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator_));
    if (FAILED(hr) || allocator_ == nullptr) {
        error = "D3D12Copier：CreateCommandAllocator 失败：" + HResultString(hr);
        return false;
    }
    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(), nullptr,
                                    IID_PPV_ARGS(&commandList_));
    if (FAILED(hr) || commandList_ == nullptr) {
        error = "D3D12Copier：CreateCommandList 失败：" + HResultString(hr);
        return false;
    }
    hr = commandList_->Close();
    if (FAILED(hr)) {
        error = "D3D12Copier：首次 Close 失败：" + HResultString(hr);
        return false;
    }
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr) || fence_ == nullptr) {
        error = "D3D12Copier：CreateFence 失败：" + HResultString(hr);
        return false;
    }
    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fenceEvent_ == nullptr) {
        error = "D3D12Copier：CreateEventW 失败";
        return false;
    }
    fenceValue_ = 0;
    return true;
}

bool D3D12Copier::EnsureDestination(uint32_t width, uint32_t height, DXGI_FORMAT format, std::string& error) {
    if (destination_ != nullptr && destinationWidth_ == width && destinationHeight_ == height &&
        destinationFormat_ == format) {
        return true;
    }
    destination_.Reset();
    destinationState_ = D3D12_RESOURCE_STATE_COMMON;

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    const HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                        IID_PPV_ARGS(&destination_));
    if (FAILED(hr) || destination_ == nullptr) {
        error = "D3D12Copier：创建自有目标纹理失败（" + std::to_string(width) + "×" + std::to_string(height) +
                "）：" + HResultString(hr);
        return false;
    }
    destinationWidth_ = width;
    destinationHeight_ = height;
    destinationFormat_ = format;
    return true;
}

bool D3D12Copier::EnsureReadback(std::string& error) {
    if (destination_ == nullptr) {
        error = "D3D12Copier：读回前目标纹理为空";
        return false;
    }
    D3D12_RESOURCE_DESC desc = destination_->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
    UINT rowCount = 0;
    UINT64 rowSize = 0;
    UINT64 totalBytes = 0;
    device_->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rowCount, &rowSize, &totalBytes);
    if (totalBytes == 0) {
        error = "D3D12Copier：GetCopyableFootprints 返回 0 字节";
        return false;
    }
    if (readback_ != nullptr && readbackTotalBytes_ >= totalBytes) {
        readbackFootprint_ = footprint;
        readbackRowCount_ = rowCount;
        readbackRowSize_ = rowSize;
        readbackTotalBytes_ = totalBytes;
        return true;
    }
    readback_.Reset();
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC bufferDesc = {};
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width = totalBytes;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.SampleDesc.Quality = 0;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    bufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
    const HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&readback_));
    if (FAILED(hr) || readback_ == nullptr) {
        error = "D3D12Copier：创建 READBACK 缓冲失败：" + HResultString(hr);
        return false;
    }
    readbackFootprint_ = footprint;
    readbackRowCount_ = rowCount;
    readbackRowSize_ = rowSize;
    readbackTotalBytes_ = totalBytes;
    return true;
}

bool D3D12Copier::SubmitAndWait(std::string& error) {
    const HRESULT closeResult = commandList_->Close();
    if (FAILED(closeResult)) {
        error = "D3D12Copier：Close 命令列表失败：" + HResultString(closeResult);
        return false;
    }
    ID3D12CommandList* lists[] = {commandList_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    ++fenceValue_;
    HRESULT hr = queue_->Signal(fence_.Get(), fenceValue_);
    if (FAILED(hr)) {
        error = "D3D12Copier：队列 Signal 失败：" + HResultString(hr);
        return false;
    }
    if (fence_->GetCompletedValue() < fenceValue_) {
        hr = fence_->SetEventOnCompletion(fenceValue_, fenceEvent_);
        if (FAILED(hr)) {
            error = "D3D12Copier：SetEventOnCompletion 失败：" + HResultString(hr);
            return false;
        }
        const DWORD wait = WaitForSingleObject(fenceEvent_, 10000);
        if (wait != WAIT_OBJECT_0) {
            error = "D3D12Copier：等待 GPU 完成超时（10 秒，WaitForSingleObject=" + std::to_string(wait) + "）";
            return false;
        }
    }
    return true;
}

bool D3D12Copier::CopyFrame(HANDLE sharedHandle, const TextureDescInfo& cefInfo, uint32_t frameIndex,
                            FramePixels& pixels, double& pathMilliseconds, std::string& error) {
    pixels = {};
    pathMilliseconds = 0.0;
    const double start = NowMilliseconds();

    std::string validationError;
    if (!ValidateD3D11Desc(cefInfo, validationError)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：拷前校验拒绝：" + validationError;
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D12Resource> source;
    HRESULT hr = device_->OpenSharedHandle(sharedHandle, IID_PPV_ARGS(&source));
    if (FAILED(hr) || source == nullptr) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：OpenSharedHandle 失败：" + HResultString(hr);
        return false;
    }

    const D3D12_RESOURCE_DESC sourceDesc = source->GetDesc();
    std::vector<std::string> failures;
    if (sourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) {
        failures.push_back("Dimension 不是 TEXTURE2D");
    }
    if (sourceDesc.Width != cefInfo.width || sourceDesc.Height != cefInfo.height) {
        failures.push_back("D3D12 尺寸 " + std::to_string(sourceDesc.Width) + "×" +
                           std::to_string(sourceDesc.Height) + " 与 D3D11 描述 " + std::to_string(cefInfo.width) +
                           "×" + std::to_string(cefInfo.height) + " 不符");
    }
    if (sourceDesc.Format != static_cast<DXGI_FORMAT>(cefInfo.dxgiFormat)) {
        failures.push_back("D3D12 格式 " + std::to_string(static_cast<int>(sourceDesc.Format)) +
                           " 与 D3D11 格式 " + std::to_string(cefInfo.dxgiFormat) + " 不符");
    }
    if (sourceDesc.MipLevels != 1) {
        failures.push_back("D3D12 MipLevels=" + std::to_string(sourceDesc.MipLevels) + "（要求 1）");
    }
    if (sourceDesc.DepthOrArraySize != 1) {
        failures.push_back("D3D12 DepthOrArraySize=" + std::to_string(sourceDesc.DepthOrArraySize) + "（要求 1）");
    }
    if (sourceDesc.SampleDesc.Count != 1) {
        failures.push_back("D3D12 SampleDesc.Count=" + std::to_string(sourceDesc.SampleDesc.Count) + "（要求 1）");
    }
    // 源纹理的 simultaneous-access 不能拒绝：D3D12 OpenSharedHandle 打开 D3D11 共享纹理时，
    // 平台会把这个标志标出来（D3D11 纹理没有 D3D12 状态跟踪，按同时可访问处理）。
    // godot-cef 的 validate_copy_resources（windows/d3d12.rs:259-301）也只检查
    // destination_desc.Flags，不检查 source_desc.Flags；这里记录源标志，校验项留在目标侧。
    const bool sourceSimultaneous =
        (sourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0;
    if (!sourceFlagLogged_) {
        Log("[3.1] D3D12 源纹理 Flags=0x%08X（ALLOW_SIMULTANEOUS_ACCESS=%d；D3D11 共享纹理互操作常态，"
            "源全程保持 COMMON，不做 COPY_SOURCE 状态转换）",
            static_cast<unsigned int>(sourceDesc.Flags), sourceSimultaneous ? 1 : 0);
        sourceFlagLogged_ = true;
    }
    if (!failures.empty()) {
        std::string joined;
        for (const std::string& failure : failures) {
            if (!joined.empty()) {
                joined += "；";
            }
            joined += failure;
        }
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：打开后校验拒绝：" + joined;
        return false;
    }

    if (!EnsureDestination(sourceDesc.Width, sourceDesc.Height, sourceDesc.Format, error)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：" + error;
        return false;
    }
    const D3D12_RESOURCE_DESC destinationDesc = destination_->GetDesc();
    if ((destinationDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0) {
        error = "D3D12 第 " + std::to_string(frameIndex) +
                " 帧：目标纹理含 ALLOW_SIMULTANEOUS_ACCESS（自有 COPY_DEST 纹理必须为 NONE）";
        return false;
    }

    hr = allocator_->Reset();
    if (FAILED(hr)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：命令分配器 Reset 失败：" + HResultString(hr);
        return false;
    }
    hr = commandList_->Reset(allocator_.Get(), nullptr);
    if (FAILED(hr)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：命令列表 Reset 失败：" + HResultString(hr);
        return false;
    }

    D3D12_RESOURCE_BARRIER barriers[2] = {};
    UINT barrierCount = 0;
    if (!sourceSimultaneous) {
        barriers[barrierCount++] =
            MakeTransition(source.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    if (destinationState_ != D3D12_RESOURCE_STATE_COPY_DEST) {
        barriers[barrierCount++] = MakeTransition(destination_.Get(), destinationState_,
                                                  D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (barrierCount > 0) {
        commandList_->ResourceBarrier(barrierCount, barriers);
    }
    commandList_->CopyResource(destination_.Get(), source.Get());

    D3D12_RESOURCE_BARRIER afterBarriers[2] = {};
    UINT afterCount = 0;
    if (!sourceSimultaneous) {
        afterBarriers[afterCount++] =
            MakeTransition(source.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
    afterBarriers[afterCount++] =
        MakeTransition(destination_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (afterCount > 0) {
        commandList_->ResourceBarrier(afterCount, afterBarriers);
    }

    if (!SubmitAndWait(error)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：" + error;
        return false;
    }
    destinationState_ = D3D12_RESOURCE_STATE_COPY_SOURCE;
    pathMilliseconds = NowMilliseconds() - start;
    source.Reset();

    if (!EnsureReadback(error)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：" + error;
        return false;
    }
    hr = allocator_->Reset();
    if (FAILED(hr)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：读回命令分配器 Reset 失败：" + HResultString(hr);
        return false;
    }
    hr = commandList_->Reset(allocator_.Get(), nullptr);
    if (FAILED(hr)) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：读回命令列表 Reset 失败：" + HResultString(hr);
        return false;
    }
    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = readback_.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = readbackFootprint_;
    destination.PlacedFootprint.Offset = 0;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation = {};
    sourceLocation.pResource = destination_.Get();
    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sourceLocation.SubresourceIndex = 0;
    commandList_->CopyTextureRegion(&destination, 0, 0, 0, &sourceLocation, nullptr);
    D3D12_RESOURCE_BARRIER backBarrier =
        MakeTransition(destination_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    commandList_->ResourceBarrier(1, &backBarrier);
    if (!SubmitAndWait(error)) {
        destinationState_ = D3D12_RESOURCE_STATE_COPY_SOURCE;
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧（读回）：" + error;
        return false;
    }
    destinationState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    void* mapped = nullptr;
    hr = readback_->Map(0, nullptr, &mapped);
    if (FAILED(hr) || mapped == nullptr) {
        error = "D3D12 第 " + std::to_string(frameIndex) + " 帧：Map 读回缓冲失败：" + HResultString(hr);
        return false;
    }
    pixels.width = destinationWidth_;
    pixels.height = destinationHeight_;
    pixels.bgra = destinationFormat_ == DXGI_FORMAT_B8G8R8A8_UNORM;
    const size_t rowBytes = static_cast<size_t>(pixels.width) * 4ull;
    pixels.data.resize(rowBytes * pixels.height);
    const auto* sourceBytes = static_cast<const uint8_t*>(mapped);
    for (uint32_t row = 0; row < pixels.height; ++row) {
        std::memcpy(pixels.data.data() + static_cast<size_t>(row) * rowBytes,
                    sourceBytes + static_cast<size_t>(row) * readbackFootprint_.Footprint.RowPitch, rowBytes);
    }
    readback_->Unmap(0, nullptr);
    return true;
}

}  // namespace cef_spike
