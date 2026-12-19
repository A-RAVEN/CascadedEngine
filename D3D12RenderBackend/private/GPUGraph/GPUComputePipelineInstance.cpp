#include "GPUComputePipelineInstance.h"
#include <RenderBackend_D3D12.h>
#include <Utils/InterfaceTranslation.h>
#include <D3D12Debug.h>
namespace graphics_backend
{
	void GPUComputePipelineInstance::Init(RenderBackend_D3D12* app, ShaderInfo const& shaderInfo, castl::string_view kernel,
		ShaderLibraryVersion const& version)
	{
		ShaderFileInfo const* pshaderFileInfo = app->GetShaderFileInfo(shaderInfo, version);
		ShaderSetData shaderSetData = app->GetShaderCodes(shaderInfo, version, kernel);
		m_RootSignature = app->GetRootSignature(version, pshaderFileInfo->shaderBindingInfo.serializedRootSignatureData);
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

#ifdef CA_SHADER_LIFETIME_PROBES
	bool GPUComputePipelineManager::HasPipeline()
	{
		// The outer dictionary can contain a shader with no successfully created kernel.
		bool present = false;
		m_SharedDic.for_each([&](ShaderInfo const&, KernelPipelines const& kernels) { present |= !kernels.empty(); });
		return present;
	}
#endif

	GPUComputePipelineInstance const* GPUComputePipelineManager::GetPipelineState(ShaderInfo const& stateKey,
		castl::string const& kernel, ShaderLibraryVersion const& version)
	{
		auto& kernels = m_SharedDic.get_or_create(stateKey, []() { return KernelPipelines{}; })->second;
		auto& inst = kernels.get_or_create(kernel.empty() ? CANAME("<default>") : cacore::NameHash(kernel), [&]() -> GPUComputePipelineInstance
		{
			GPUComputePipelineInstance newInstance;
			newInstance.Init(GetApp(), stateKey, kernel, version);
			return newInstance;
		})->second;
		return &inst;
	}
}
