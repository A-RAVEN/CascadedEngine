#pragma once
// D3D12 直开 CEF 共享句柄 + COMMON↔COPY_SOURCE 屏障 + CopyResource + fence CPU 等（design D3/D3.1）。

#include "probe_common.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace cef_spike {

class D3D12Copier {
public:
    ~D3D12Copier();
    bool Initialize(ID3D12Device* device, std::string& error);
    bool CopyFrame(HANDLE sharedHandle, const TextureDescInfo& cefInfo, uint32_t frameIndex, FramePixels& pixels,
                   double& pathMilliseconds, std::string& error);

    // 供门控 multi-mip-texture 复用：只校验，不打开/拷贝。返回 false 时 error 里点名不符项。
    static bool ValidateD3D11Desc(const TextureDescInfo& info, std::string& error);

private:
    bool EnsureDestination(uint32_t width, uint32_t height, DXGI_FORMAT format, std::string& error);
    bool EnsureReadback(std::string& error);
    bool SubmitAndWait(std::string& error);

    ID3D12Device* device_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator_;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    HANDLE fenceEvent_ = nullptr;
    uint64_t fenceValue_ = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> destination_;
    uint32_t destinationWidth_ = 0;
    uint32_t destinationHeight_ = 0;
    DXGI_FORMAT destinationFormat_ = DXGI_FORMAT_UNKNOWN;
    D3D12_RESOURCE_STATES destinationState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> readback_;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT readbackFootprint_ = {};
    UINT readbackRowCount_ = 0;
    UINT64 readbackRowSize_ = 0;
    uint64_t readbackTotalBytes_ = 0;
    bool sourceFlagLogged_ = false;
};

}  // namespace cef_spike
