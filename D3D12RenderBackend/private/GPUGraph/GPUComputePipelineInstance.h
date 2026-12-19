#pragma once
#include <Utils/D3D12SubobjectBase.h>
//#include <GPUGraph.h>
//#include <CASTL/CAArrayRef.h>
#include <ResourceManagment/GPUResourceStates.h>
#include <ShaderLibrary/D3D12ShaderStruct.h>
#include <CACore/CASharedDic.h>
#include "GPUResourceBindingInstance.h"

namespace graphics_backend
{
	class GPUComputePipelineInstance
	{
	public:
		void Init(RenderBackend_D3D12* app, ShaderInfo const& shaderInfo, castl::string_view kernel,
			ShaderLibraryVersion const& version);
		ComPtr<ID3D12PipelineState> Get() const
		{
			return m_PipelineState;
		}
		ComPtr<ID3D12RootSignature> const& GetRootSignature() const
		{
			return m_RootSignature;
		}
		int GetResourceHeapParamID() const {
			return m_ResourceHeapParamIndex;
		}
		int GetSamplerHeapParamID() const {
			return m_SamplerHeapParamIndex;
		}
	private:
		ComPtr<ID3D12PipelineState> m_PipelineState;
		ComPtr<ID3D12RootSignature> m_RootSignature;
		int m_ResourceHeapParamIndex;
		int m_SamplerHeapParamIndex;
	};

	class GPUComputePipelineManager : public D3D12SubobjectBase
	{
	public:
		GPUComputePipelineManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app) {}
		void Release() override;
		GPUComputePipelineInstance const* GetPipelineState(ShaderInfo const& stateKey, castl::string const& kernel,
			ShaderLibraryVersion const& version);
#ifdef CA_SHADER_LIFETIME_PROBES
		bool HasPipeline();
#endif
	private:
		using KernelPipelines = castl::shared_dic<cacore::NameHash, GPUComputePipelineInstance>;
		castl::shared_dic<ShaderInfo, KernelPipelines> m_SharedDic;
	};
}
