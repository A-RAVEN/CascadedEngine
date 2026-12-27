#include "WindowContext.h"
#include "D3D12Debug.h"
#include "RenderBackend_D3D12.h"

namespace graphics_backend
{
    namespace
    {
        constexpr UINT kSwapchainBufferCount = 3;

        bool InteractiveVsyncEnabled()
        {
            char disableBuf[16]{};
            if (GetEnvironmentVariableA("CASCADED_DISABLE_VSYNC", disableBuf, sizeof(disableBuf)) > 0
                && disableBuf[0] == '1' && disableBuf[1] == '\0')
            {
                return false;
            }
            char vsyncBuf[16]{};
            return GetEnvironmentVariableA("CASCADED_VSYNC", vsyncBuf, sizeof(vsyncBuf)) > 0
                && vsyncBuf[0] == '1' && vsyncBuf[1] == '\0';
        }
    }

	WindowContext::WindowContext(RenderBackend_D3D12* app, castl::shared_ptr<cawindow::IWindow> windowHandle)
        : D3D12SubobjectBase(app)
	{
		m_WindowHandle = windowHandle;

        HWND winHandle = *static_cast<HWND*>(m_WindowHandle->GetNativeWindowHandle());
        HINSTANCE winInstHandle = *static_cast<HINSTANCE*>(m_WindowHandle->GetWindowSystem()->GetSystemNativeHandle());
        int width, height;
        m_WindowHandle->GetWindowSize(width, height);
        DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
        swapChainDesc.BufferCount = kSwapchainBufferCount;
        swapChainDesc.Width = width;
        swapChainDesc.Height = height;
        swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swapChainDesc.SampleDesc.Count = 1;

        m_BackBufferDesc = GPUTextureDescriptor::Create(width, height
            , ETextureFormat::E_R8G8B8A8_UNORM, ETextureType::e2D, 1, 1, EMultiSampleCount::e1);

        ComPtr<IDXGISwapChain1> swapChain;
        ThrowIfFailed(GetApp()->GetFactory()->CreateSwapChainForHwnd(
            GetApp()->GetPresentQueue().Get(),        // Swap chain needs the queue so that it can force a flush on it.
            winHandle,
            &swapChainDesc,
            nullptr,
            nullptr,
            &swapChain
        ));

        ThrowIfFailed(swapChain.As(&m_Swapchain));
        m_BackBufferIndex = m_Swapchain->GetCurrentBackBufferIndex();

        for (UINT32 bufferID = 0; bufferID < kSwapchainBufferCount; ++bufferID)
        {
            ComPtr<ID3D12Resource> backBuffer;
            ThrowIfFailed(swapChain->GetBuffer(bufferID, IID_PPV_ARGS(&backBuffer)));
            m_BackBuffers.push_back({ backBuffer, TextureResourceViews{}, ResourceState::PresentState()});
        }
        UpdateBackBufferExtent();
	}

    void WindowContext::UpdateBackBufferExtent()
    {
        auto const actual = GetCurrentBackBufferResource()->GetDesc();
        m_BackBufferDesc.width = static_cast<uint32_t>(actual.Width);
        m_BackBufferDesc.height = actual.Height;
    }

    uint2 WindowContext::GetSizeSafe() const
    {
        int width = 0, height = 0;
        m_WindowHandle->GetWindowSize(width, height);
        HWND const hwnd = *static_cast<HWND*>(m_WindowHandle->GetNativeWindowHandle());
        if (IsIconic(hwnd) || width <= 0 || height <= 0) return {0, 0};
        return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    }
    bool WindowContext::NeedResize()
    {
        auto const target = GetSizeSafe();
        return target.x != 0 && target.y != 0
            && (target.x != m_BackBufferDesc.width || target.y != m_BackBufferDesc.height);
    }

    void WindowContext::CheckResize()
    {
        auto const targetSize = GetSizeSafe();
        if (targetSize.x == 0 || targetSize.y == 0
            || (targetSize.x == m_BackBufferDesc.width && targetSize.y == m_BackBufferDesc.height))
            return;

        m_BackBuffers.clear();
        ThrowIfFailed(m_Swapchain->ResizeBuffers(kSwapchainBufferCount, targetSize.x, targetSize.y, DXGI_FORMAT_R8G8B8A8_UNORM, 0));
        m_BackBufferIndex = m_Swapchain->GetCurrentBackBufferIndex();
        for (UINT32 bufferID = 0; bufferID < kSwapchainBufferCount; ++bufferID)
        {
            ComPtr<ID3D12Resource> backBuffer;
            ThrowIfFailed(m_Swapchain->GetBuffer(bufferID, IID_PPV_ARGS(&backBuffer)));
            m_BackBuffers.push_back({ backBuffer, TextureResourceViews{}, ResourceState::PresentState() });
        }
        UpdateBackBufferExtent();
    }
    GPUTextureDescriptor const& WindowContext::GetBackbufferDescriptor() const
    {
        return  m_BackBufferDesc;
    }
    ComPtr<ID3D12Resource> const& WindowContext::GetCurrentBackBufferResource() const
    {
        return m_BackBuffers[m_BackBufferIndex].backbufferResource;
    }
    DescriptorAllocation WindowContext::EnsureCurrentBackBufferRTV()
    {
        auto& currentBuffer = m_BackBuffers[m_BackBufferIndex];
        return currentBuffer.resourceViews.EnsureRTV(GetApp(), GetApp()->GetCommonDescriptorAllocatorSet(), m_Mutex
            , currentBuffer.backbufferResource.Get(), m_BackBufferDesc
            , GPUTextureView::CreateDefaultForRenderTarget(m_BackBufferDesc.format));
    }
    ResourceState const& WindowContext::GetCurrentBackBufferResourceState() const
    {
        return m_BackBuffers[m_BackBufferIndex].resourceState;
    }
    void WindowContext::ApplyCurrentBackBufferResourceState(ResourceState const& resourceState)
    {
        m_BackBuffers[m_BackBufferIndex].resourceState = resourceState;
    }
    HRESULT WindowContext::Present()
    {
        UINT const syncInterval = InteractiveVsyncEnabled() ? 1u : 0u;
        HRESULT hr = m_Swapchain->Present(syncInterval, 0);
        if (SUCCEEDED(hr))
            m_BackBufferIndex = m_Swapchain->GetCurrentBackBufferIndex();
        return hr;
    }
}
