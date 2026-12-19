#pragma once
#include <D3D12Includes.h>
#include <Utils/D3D12SubobjectBase.h>
#include <CACore/CASharedDic.h>

namespace graphics_backend
{
	class RootSignatureManager : public D3D12SubobjectBase
	{
	public:
		RootSignatureManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app) {};
		// D7: device children must die before the device. The backend also
		// destroys all generation-scoped managers before resetting m_Device.
		void Release() override;
		ComPtr<ID3D12RootSignature> GetRootSignature(ComPtr<ID3DBlob> const& blob);
	private:
		castl::shared_dic<ComPtr<ID3DBlob>, ComPtr<ID3D12RootSignature>> m_RootSignatures;
	};
}
