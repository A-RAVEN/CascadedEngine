#include "GPUComputePipelineInstance.h"
#include <RenderBackend_D3D12.h>
#include <Utils/InterfaceTranslation.h>
#include <D3D12Debug.h>
namespace graphics_backend
{
	void GPUComputePipelineInstance::Init(RenderBackend_D3D12* app, ShaderInfo const& shaderInfo, castl::string_view kernel)
	{
		ShaderFileInfo const* pshaderFileInfo = app->GetShaderFileInfo(shaderInfo);
		ShaderSetData shaderSetData = app->GetShaderCodes(shaderInfo, kernel);
		m_RootSignature = app->GetRootSignatureManager().GetRootSignature(pshaderFileInfo->shaderBindingInfo.serializedRootSignatureData);
		m_ResourceHeapParamIndex = pshaderFileInfo->shaderBindingInfo.resourceHeapParamID;
		m_SamplerHeapParamIndex = pshaderFileInfo->shaderBindingInfo.samplerHeapParamID;

		D3D12_COMPUTE_PIPELINE_STATE_DESC computePsoDesc = {};
		computePsoDesc.CS = { shaderSetData.computeShader->GetBufferPointer(), shaderSetData.computeShader->GetBufferSize() };
		computePsoDesc.pRootSignature = m_RootSignature.Get();

		ThrowIfFailed(app->GetDevice()->CreateComputePipelineState(&computePsoDesc, IID_PPV_ARGS(&m_PipelineState)));
	}

	void GPUComputePipelineManager::Release()
	{
		m_SharedDic.clear();
	}

	GPUComputePipelineInstance const* GPUComputePipelineManager::GetPipelineState(ShaderInfo const& stateKey, castl::string const& kernel)
	{
		auto& kernels = m_SharedDic.get_or_create(stateKey, []() { return KernelPipelines{}; })->second;
		auto& inst = kernels.get_or_create(kernel.empty() ? CANAME("<default>") : cacore::NameHash(kernel), [&]() -> GPUComputePipelineInstance
		{
			GPUComputePipelineInstance newInstance;
			newInstance.Init(GetApp(), stateKey, kernel);
			return newInstance;
		})->second;
		return &inst;
	}
}
