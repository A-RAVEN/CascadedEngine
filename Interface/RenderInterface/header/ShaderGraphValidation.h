#pragma once
#include <GPUGraph.h>
#include "ShaderLibraryMount.h"
#include "ShaderBindings.h"
#include <algorithm>

namespace graphics_backend
{
	// Validate before either backend acquires a frame context or starts recording commands.
	template<class Backend>
	bool ValidateShaderGraph(Backend* device, GPUGraph const& graph)
	{
		auto validate = [&](ShaderInfo const& shader, RecordedParameters const& call, ShaderStructDic const& inherited,
			bool compute, castl::string_view kernel = {})
		{
			auto ref = ShaderReference::Parse(shader.path.Get());
			auto version = graph.ResolveShaderVersion(*device, ref.library, call);
			auto const* file = device->GetShaderFileInfo(shader, version);
			if (!file) throw std::invalid_argument("Unknown shader: " + shader.path.string());
			if (std::none_of(file->entryPointToShaderProgram.begin(), file->entryPointToShaderProgram.end(),
				[compute, kernel](auto const& program) {
					using Stage = decltype(program.shaderType);
					return program.shaderType == (compute ? Stage::eComp : Stage::eVert)
						&& (kernel.empty() || program.entryPointName.Get() == kernel);
				}))
				throw std::invalid_argument("Missing shader entry point: " + shader.path.string() + " " + castl::string(kernel));
			auto const& binding = file->reflectionData.m_BindingInfo;
			auto const& root = binding.m_BindingDataHierarchies.at(binding.m_RootHierarchyID);
			for (auto index : root.m_SubBindingHierarchies)
			{
				auto const& required = binding.m_BindingDataHierarchies.at(index);
				auto get = [&](ShaderStructDic const& blocks) -> ShaderStruct const* {
					auto it = blocks.find(required.m_Name);
					return it == blocks.end() ? nullptr : it->second.get();
				};
				auto* block = get(call.FrozenParameters());
				if (!block) block = get(inherited);
				if (!block) throw std::invalid_argument("Missing shader block " + ref.Qualify(required.m_Name.Get()));
				if (!block->CheckOwner(device, ref.library, required.m_Name.Get())) return false;
				if (block->Version() != version)
					throw std::invalid_argument(ref.Qualify(required.m_Name.Get()) + " stale or foreign shader version");
				if (block->GetStructTypeName() != required.m_TypeName)
					throw std::invalid_argument("Unexpected block layout: " + ref.Qualify(required.m_Name.Get()));
				if (auto const* parameters = block->Parameters())
				{
					auto const& selected = parameters->Layout();
					auto module = ref.entry + ".slang";
					auto path = std::string(required.m_Name.c_str()) + "->";
					if (selected.generation != version)
						throw std::invalid_argument(ref.Qualify(path) + " stale or foreign shader layout");
					if (selected.module != module || selected.Root().path != path)
						parameters->CheckUse(device->ResolveShaderLayoutAt(version, required.m_TypeName.c_str(), module, path));
					parameters->ValidateResources(graph);
					if (UsesShaderBindings(*selected.layout)) ValidateShaderBindingElements(*parameters);
				}
			}
			return true;
		};
		try
		{
			// A graph can have no shader at all. Validate raw handle paths
			// independently of upload storage and shader reflection.
			auto check = [device](auto const& handle) {
				if (!MatchesResourceOwner(handle, device))
					throw std::invalid_argument("Invalid or foreign graph resource owner");
			};
			if (graph.PendingUploadBytes()) throw std::invalid_argument("Unfinished shader upload");
			for (auto const& stage : graph.GetDataTransfers())
			{
				for (auto const& [handle, data] : stage.m_BufferDataUploads)
				{
					if (data.storage && handle.GetType() != BufferHandle::BufferType::External)
						throw std::invalid_argument("Missing shader upload destination");
					check(handle);
				}
				for (auto const& upload : stage.m_ImageDataUploads) check(upload.first);
				for (auto const& transfer : stage.m_ExternalTextureTransfers)
					if (transfer.target.IsValid()) check(transfer.target);
			}
			auto const& finalize = graph.GetFinalizePass();
			for (auto const& entry : finalize.m_ImageUsages) check(entry.first);
			for (auto const& image : finalize.m_PresentBackBuffers) check(image);
			for (auto const& pass : graph.GetRenderPasses())
			{
				for (auto const& image : pass.GetAttachments()) check(image);
				for (auto const& batch : pass.GetDrawCallBatches())
				{
					for (auto const& draw : batch.m_DrawCalls)
					{
						for (auto const& vertex : draw.GetVertexBuffers()) check(vertex.second);
						if (draw.GetDrawInfo().drawIndexed) check(draw.GetIndexBuffer().indexBufferHandle);
					}
					if (!validate(batch.pipelineStateDesc.m_ShaderInfo.isValid() ? batch.pipelineStateDesc.m_ShaderInfo :
						pass.GetPipelineStates().m_ShaderInfo, batch, pass.FrozenParameters(), false)) return false;
				}
			}
			for (auto const& pass : graph.GetComputePasses())
				for (auto const& dispatch : pass.dispatchs)
					if (!validate(dispatch.m_ShaderInfo, dispatch, pass.FrozenParameters(), true,
						dispatch.kernelName)) return false;
			return true;
		}
		catch (std::exception const& error)
		{
			CA_LOG_ERR("Shader binding: {}", error.what());
			return false;
		}
	}
}
