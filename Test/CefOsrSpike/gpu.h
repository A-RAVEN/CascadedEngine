#pragma once
// DXGI 适配器枚举、D3D11 打开 CEF 共享纹理、D3D12 设备与纹理读回（cef-accelerated-osr-spike）。
//
// 适配器一致性是第一优先级（design D3/调研 #117）：引擎设备选定的适配器 ID 会传给 CEF 的
// --gpu-vendor-id/--gpu-device-id，CEF 帧到达后再用纹理真正所在的适配器 LUID 对账。

#include "probe_common.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace cef_spike {

struct AdapterInfo {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    LUID luid{};
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    uint64_t dedicatedVideoMemory = 0;
    bool software = false;
    bool supportsD3D12 = false;
    std::wstring description;

    std::string LuidText() const;
};

class GpuContext {
public:
    bool Initialize(Backend backend, std::string& error);
    bool CreateD3D12Device(std::string& error);
    bool QueryDisplayRefreshRate(uint32_t& refreshHz, std::wstring& outputName);
    bool OpenCefTexture(HANDLE handle, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture, TextureDescInfo& info,
                        int& adapterIndex, std::string& error);
    const AdapterInfo* SharedOwner(HANDLE handle, std::string& error) const;
    bool ReadbackTexture(ID3D11Texture2D* texture, FramePixels& pixels, std::string& error);

    const AdapterInfo& engine_adapter() const { return adapters_[static_cast<size_t>(engine_index_)]; }
    int engine_index() const { return engine_index_; }
    const std::vector<AdapterInfo>& adapters() const { return adapters_; }
    ID3D12Device* d3d12_device() const { return d3d12_device_.Get(); }
    ID3D11Device* d3d11_device() const {
        return engine_index_ >= 0 ? d3d11_devices_[static_cast<size_t>(engine_index_)].Get() : nullptr;
    }
    ID3D11DeviceContext* d3d11_context() const {
        return engine_index_ >= 0 ? d3d11_contexts_[static_cast<size_t>(engine_index_)].Get() : nullptr;
    }

private:
    bool EnumerateAdapters(std::string& error);
    bool PickEngineAdapter(std::string& error);
    bool CreateD3D11Devices(std::string& error);

    std::vector<AdapterInfo> adapters_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Device>> d3d11_devices_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11DeviceContext>> d3d11_contexts_;
    int engine_index_ = -1;
    Microsoft::WRL::ComPtr<ID3D12Device> d3d12_device_;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory_;
};

// 多 mip 异形纹理（门控 multi-mip-texture 用）。D3D11 的共享纹理强制 MipLevels=1，
// 创建 MipLevels=2 的共享纹理会直接 E_INVALIDARG；这里创建一张真实的多 mip 非共享
// D3D11 纹理，把它的真实 GetDesc 喂给与 CEF 帧相同的校验函数，验证拒绝逻辑。
bool CreateMultiMipProbeTexture(ID3D11Device* device, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                                TextureDescInfo& info, std::string& error);

}  // namespace cef_spike
