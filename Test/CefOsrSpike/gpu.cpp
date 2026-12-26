#include "gpu.h"

#include <d3d12.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <set>

namespace cef_spike {

namespace {

const char* DxgiFormatName(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "DXGI_FORMAT_B8G8R8A8_UNORM";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "DXGI_FORMAT_R8G8B8A8_UNORM";
        default: return "其它 DXGI_FORMAT";
    }
}

}  // namespace

std::string AdapterInfo::LuidText() const {
    char buffer[48] = {};
    std::snprintf(buffer, sizeof(buffer), "%08lX:%08lX", static_cast<unsigned long>(luid.HighPart),
                  static_cast<unsigned long>(luid.LowPart));
    return buffer;
}

bool GpuContext::EnumerateAdapters(std::string& error) {
    adapters_.clear();
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        error = "CreateDXGIFactory1 失败：" + HResultString(hr);
        return false;
    }
    factory_ = factory;

    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        hr = factory_->EnumAdapters1(index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (FAILED(hr)) {
            error = "EnumAdapters1 失败：" + HResultString(hr);
            return false;
        }
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc))) {
            continue;
        }
        AdapterInfo info;
        info.adapter = adapter;
        info.luid = desc.AdapterLuid;
        info.vendorId = desc.VendorId;
        info.deviceId = desc.DeviceId;
        info.dedicatedVideoMemory = desc.DedicatedVideoMemory;
        info.software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        info.description = desc.Description;

        // 只做能力探测，不保留设备；D3D12 不是所有适配器都支持（虚拟显示适配器就常不支持）。
        Microsoft::WRL::ComPtr<ID3D12Device> probeDevice;
        const HRESULT probe = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&probeDevice));
        info.supportsD3D12 = SUCCEEDED(probe) && probeDevice != nullptr;
        adapters_.push_back(std::move(info));
    }

    if (adapters_.empty()) {
        error = "DXGI 没有枚举到任何适配器";
        return false;
    }
    Log("[适配器] DXGI 适配器数量=%zu", adapters_.size());
    for (size_t i = 0; i < adapters_.size(); ++i) {
        const AdapterInfo& info = adapters_[i];
        Log("[适配器] #%zu LUID=%s vendor=0x%04X device=0x%04X 显存=%llu MB 软件=%d D3D12=%d 名称=%s", i,
            info.LuidText().c_str(), info.vendorId, info.deviceId,
            static_cast<unsigned long long>(info.dedicatedVideoMemory / (1024ull * 1024ull)), info.software ? 1 : 0,
            info.supportsD3D12 ? 1 : 0, WideToUtf8(info.description).c_str());
    }
    return true;
}

bool GpuContext::PickEngineAdapter(std::string& error) {
    int best = -1;
    uint64_t bestMemory = 0;
    for (size_t i = 0; i < adapters_.size(); ++i) {
        const AdapterInfo& info = adapters_[i];
        if (info.software || !info.supportsD3D12) {
            continue;
        }
        if (best < 0 || info.dedicatedVideoMemory > bestMemory) {
            best = static_cast<int>(i);
            bestMemory = info.dedicatedVideoMemory;
        }
    }
    if (best < 0) {
        // 没有独立显存时退而求其次：只要支持 D3D12 的非软件适配器。
        for (size_t i = 0; i < adapters_.size(); ++i) {
            if (!adapters_[i].software && adapters_[i].supportsD3D12) {
                best = static_cast<int>(i);
                break;
            }
        }
    }
    if (best < 0) {
        error = "没有找到支持 D3D12 的硬件适配器（CEF 加速帧要求同一适配器）";
        return false;
    }
    engine_index_ = best;
    const AdapterInfo& engine = adapters_[static_cast<size_t>(engine_index_)];
    Log("[适配器] 引擎设备选定 #%d LUID=%s vendor=0x%04X device=0x%04X 名称=%s", engine_index_,
        engine.LuidText().c_str(), engine.vendorId, engine.deviceId, WideToUtf8(engine.description).c_str());
    return true;
}

bool GpuContext::CreateD3D11Devices(std::string& error) {
    d3d11_devices_.clear();
    d3d11_devices_.resize(adapters_.size());
    d3d11_contexts_.clear();
    d3d11_contexts_.resize(adapters_.size());
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    for (size_t i = 0; i < adapters_.size(); ++i) {
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_10_0;
        HRESULT hr = D3D11CreateDevice(adapters_[i].adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                       static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                       &d3d11_devices_[i], &level, &d3d11_contexts_[i]);
        if (FAILED(hr)) {
            Log("[适配器] #%zu 创建 D3D11 设备失败：%s（该适配器无法用于打开 CEF 纹理）", i,
                HResultString(hr).c_str());
            d3d11_devices_[i].Reset();
            d3d11_contexts_[i].Reset();
        } else {
            Log("[适配器] #%zu D3D11 设备就绪（feature level 0x%X）", i, static_cast<unsigned int>(level));
        }
    }
    if (engine_index_ < 0 || d3d11_devices_[static_cast<size_t>(engine_index_)] == nullptr) {
        error = "引擎适配器上的 D3D11 设备创建失败";
        return false;
    }
    return true;
}

bool GpuContext::CreateD3D12Device(std::string& error) {
    if (engine_index_ < 0) {
        error = "创建 D3D12 设备前没有选定引擎适配器";
        return false;
    }
    const AdapterInfo& engine = adapters_[static_cast<size_t>(engine_index_)];
    HRESULT hr = D3D12CreateDevice(engine.adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d3d12_device_));
    if (FAILED(hr) || d3d12_device_ == nullptr) {
        error = "D3D12CreateDevice 失败：" + HResultString(hr);
        return false;
    }
    const LUID id = d3d12_device_->GetAdapterLuid();
    if (id.LowPart != engine.luid.LowPart || id.HighPart != engine.luid.HighPart) {
        error = "D3D12 device LUID does not match selected DXGI adapter";
        return false;
    }
    Log("DEVICE d3d12 vendor=%u device=%u luid=%s", engine.vendorId, engine.deviceId, engine.LuidText().c_str());
    Log("[D3D12] 设备创建成功（引擎适配器 #%d）", engine_index_);
    return true;
}

bool GpuContext::Initialize(Backend backend, std::string& error) {
    if (!EnumerateAdapters(error)) {
        return false;
    }
    if (!PickEngineAdapter(error)) {
        return false;
    }
    if (!CreateD3D11Devices(error)) {
        return false;
    }
    if (backend == Backend::D3D12) {
        if (!CreateD3D12Device(error)) {
            return false;
        }
    }
    return true;
}

bool GpuContext::QueryDisplayRefreshRate(uint32_t& refreshHz, std::wstring& outputName) {
    refreshHz = 0;
    outputName.clear();
    if (adapters_.empty()) {
        return false;
    }
    std::set<uint32_t> rates;
    // 不只在引擎适配器上找：笔记本 dGPU 可能没有输出，桌面刷新率挂在核显/虚拟显示适配器上。
    // 任务 5.1 只要求把本机显示器实测刷新率落盘；帧率判据仍锚 windowless_frame_rate=60。
    for (size_t adapterIndex = 0; adapterIndex < adapters_.size(); ++adapterIndex) {
        const AdapterInfo& adapter = adapters_[adapterIndex];
        for (UINT outputIndex = 0;; ++outputIndex) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            const HRESULT hr = adapter.adapter->EnumOutputs(outputIndex, &output);
            if (hr == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(hr) || output == nullptr) {
                break;
            }
            DXGI_OUTPUT_DESC outputDesc = {};
            if (FAILED(output->GetDesc(&outputDesc))) {
                continue;
            }
            outputName = outputDesc.DeviceName;

            UINT modeCount = 0;
            if (FAILED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &modeCount, nullptr)) ||
                modeCount == 0) {
                continue;
            }
            std::vector<DXGI_MODE_DESC> modes(modeCount);
            if (FAILED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &modeCount, modes.data()))) {
                continue;
            }
            std::set<uint32_t> outputRates;
            for (const DXGI_MODE_DESC& mode : modes) {
                if (mode.RefreshRate.Denominator == 0) {
                    continue;
                }
                const uint32_t hz = static_cast<uint32_t>(
                    (static_cast<double>(mode.RefreshRate.Numerator) /
                     static_cast<double>(mode.RefreshRate.Denominator)) +
                    0.5);
                if (hz > 0) {
                    outputRates.insert(hz);
                    rates.insert(hz);
                }
            }
            std::string rateList;
            for (uint32_t hz : outputRates) {
                if (!rateList.empty()) {
                    rateList += ", ";
                }
                rateList += std::to_string(hz);
            }
            Log("[显示器] 适配器 #%zu（%s）输出 %s：GetDisplayModeList 刷新率={%s} Hz", adapterIndex,
                WideToUtf8(adapter.description).c_str(), WideToUtf8(outputDesc.DeviceName).c_str(), rateList.c_str());

            // 当前桌面模式（额外记录，判据仍锚 windowless_frame_rate=60）。
            DEVMODEW currentMode = {};
            currentMode.dmSize = sizeof(currentMode);
            if (EnumDisplaySettingsW(outputDesc.DeviceName, ENUM_CURRENT_SETTINGS, &currentMode)) {
                Log("[显示器] 当前桌面模式：%ux%u @ %u Hz（%s）", currentMode.dmPelsWidth, currentMode.dmPelsHeight,
                    currentMode.dmDisplayFrequency, WideToUtf8(outputDesc.DeviceName).c_str());
            }
        }
    }
    if (!rates.empty()) {
        refreshHz = *rates.rbegin();
        std::string list;
        for (uint32_t hz : rates) {
            if (!list.empty()) {
                list += ", ";
            }
            list += std::to_string(hz);
        }
        Log("[显示器] 全部输出刷新率集合：{%s} Hz，取最大值 %u Hz；最后输出=%s", list.c_str(), refreshHz,
            WideToUtf8(outputName).c_str());
    } else {
        Log("[显示器] GetDisplayModeList 没有读到刷新率（可能没有输出设备）");
    }
    return refreshHz > 0;
}

const AdapterInfo* GpuContext::SharedOwner(HANDLE handle, std::string& error) const {
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    LUID owner{};
    HRESULT hr = factory_.As(&factory);
    if (SUCCEEDED(hr)) hr = factory->GetSharedResourceAdapterLuid(handle, &owner);
    if (FAILED(hr)) {
        error = "GetSharedResourceAdapterLuid: " + HResultString(hr);
        return nullptr;
    }
    for (const auto& adapter : adapters_) {
        if (adapter.luid.LowPart == owner.LowPart && adapter.luid.HighPart == owner.HighPart)
            return &adapter;
    }
    error = "unknown DXGI adapter for CEF shared resource";
    return nullptr;
}

bool GpuContext::OpenCefTexture(HANDLE handle, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                                TextureDescInfo& info, int& adapterIndex, std::string& error) {
    if (handle == nullptr) {
        error = "CEF 共享纹理句柄为空";
        return false;
    }
    HRESULT lastHr = E_FAIL;

    auto tryOpenOnAdapter = [&](int index) -> bool {
        if (index < 0 || static_cast<size_t>(index) >= d3d11_devices_.size() ||
            d3d11_devices_[static_cast<size_t>(index)] == nullptr) {
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Device1> device1;
        if (FAILED(d3d11_devices_[static_cast<size_t>(index)].As(&device1)) || device1 == nullptr) {
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Texture2D> opened;
        const HRESULT hr = device1->OpenSharedResource1(handle, IID_PPV_ARGS(&opened));
        if (FAILED(hr) || opened == nullptr) {
            lastHr = hr;
            return false;
        }

        D3D11_TEXTURE2D_DESC desc = {};
        opened->GetDesc(&desc);
        info = {};
        info.width = desc.Width;
        info.height = desc.Height;
        info.dxgiFormat = static_cast<int>(desc.Format);
        info.mipLevels = desc.MipLevels;
        info.arraySize = desc.ArraySize;
        info.sampleCount = desc.SampleDesc.Count;
        info.miscFlags = desc.MiscFlags;
        info.sharedNtHandle = (desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) != 0;
        info.adapterIndex = index;

        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
        const HRESULT keyedHr = opened.As(&keyedMutex);
        info.keyedMutex = SUCCEEDED(keyedHr) && keyedMutex != nullptr;
        info.keyedMutexHr = keyedHr;

        texture = opened;
        adapterIndex = index;
        return true;
    };

    // 先试引擎适配器：CEF 被钉在同一适配器时这里必然成功，避免“虚拟显示适配器也能跨适配器打开”造成误判。
    if (tryOpenOnAdapter(engine_index_)) {
        return true;
    }
    for (size_t i = 0; i < d3d11_devices_.size(); ++i) {
        if (static_cast<int>(i) == engine_index_) {
            continue;
        }
        if (tryOpenOnAdapter(static_cast<int>(i))) {
            return true;
        }
    }
    error = "在所有适配器上用 ID3D11Device1::OpenSharedResource1 打开 CEF 共享纹理都失败，最后 HRESULT=" +
            HResultString(lastHr) + "（适配器数=" + std::to_string(d3d11_devices_.size()) + "）";
    return false;
}

bool GpuContext::ReadbackTexture(ID3D11Texture2D* texture, FramePixels& pixels, std::string& error) {
    if (texture == nullptr) {
        error = "读回纹理为空";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    texture->GetDesc(&desc);
    if (desc.SampleDesc.Count != 1) {
        error = "读回纹理的 SampleDesc.Count=" + std::to_string(desc.SampleDesc.Count) + "（只支持单采样）";
        return false;
    }
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) {
        error = std::string("读回纹理格式不支持：") + DxgiFormatName(desc.Format);
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    texture->GetDevice(&device);
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);

    D3D11_TEXTURE2D_DESC stagingDesc = {};
    stagingDesc.Width = desc.Width;
    stagingDesc.Height = desc.Height;
    stagingDesc.MipLevels = 1;
    stagingDesc.ArraySize = 1;
    stagingDesc.Format = desc.Format;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.SampleDesc.Quality = 0;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    HRESULT hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
    if (FAILED(hr) || staging == nullptr) {
        error = "创建 D3D11 staging 纹理失败：" + HResultString(hr);
        return false;
    }
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture, 0, nullptr);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || mapped.pData == nullptr) {
        error = "Map staging 纹理失败：" + HResultString(hr);
        return false;
    }

    pixels.width = desc.Width;
    pixels.height = desc.Height;
    pixels.bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
    const size_t rowBytes = static_cast<size_t>(desc.Width) * 4ull;
    pixels.data.resize(rowBytes * desc.Height);
    const auto* source = static_cast<const uint8_t*>(mapped.pData);
    for (UINT row = 0; row < desc.Height; ++row) {
        std::memcpy(pixels.data.data() + static_cast<size_t>(row) * rowBytes,
                    source + static_cast<size_t>(row) * mapped.RowPitch, rowBytes);
    }
    context->Unmap(staging.Get(), 0);
    return true;
}

bool CreateMultiMipProbeTexture(ID3D11Device* device, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                                TextureDescInfo& info, std::string& error) {
    if (device == nullptr) {
        error = "多 mip 门控：D3D11 设备为空";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.MipLevels = 2;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    // D3D11 的共享纹理必须 MipLevels=1；带 SHARED/SHARED_NTHANDLE 且 MipLevels=2 会 E_INVALIDARG。
    // 所以这张探针纹理不做共享，只取它的真实 desc 喂校验层；共享性不是本门控要判的属性。
    desc.MiscFlags = 0;
    const HRESULT hr = device->CreateTexture2D(&desc, nullptr, &texture);
    if (FAILED(hr) || texture == nullptr) {
        error = "多 mip 门控：CreateTexture2D（非共享、MipLevels=2）失败：" + HResultString(hr);
        return false;
    }
    D3D11_TEXTURE2D_DESC actual = {};
    texture->GetDesc(&actual);
    info = {};
    info.width = actual.Width;
    info.height = actual.Height;
    info.dxgiFormat = static_cast<int>(actual.Format);
    info.mipLevels = actual.MipLevels;
    info.arraySize = actual.ArraySize;
    info.sampleCount = actual.SampleDesc.Count;
    info.miscFlags = actual.MiscFlags;
    info.sharedNtHandle = false;
    info.keyedMutex = false;
    info.cefFormat = 1;  // CEF_COLOR_TYPE_BGRA_8888
    info.codedWidth = actual.Width;
    info.codedHeight = actual.Height;
    info.adapterIndex = -1;
    return true;
}

}  // namespace cef_spike
