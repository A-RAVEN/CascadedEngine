#pragma once
#include "GPUResourceOwnership.h"
#include <CASTL/CAString.h>
#include "Common.h"
// The CodeGen marker macro must be a REAL macro invocation here: the code generator decides which
// types are annotated from the preprocessor, not by scanning the source text.
#include "CodeGenMeta.h"

namespace graphics_backend
{
	struct ShaderLayoutRef;
	class GPUGraph;
	class BufferHandle;

	// Reflects this type into the generated metadata (reflection / serialization / hash). The marker
	// binds to the FIRST file- or namespace-scope type that follows it.
	CA_REFLECT(serializable)
	struct GPUBufferDescriptor
	{
		uint64_t count;
		uint64_t stride;
		uint64_t SizeInByte() const
		{
			return count * stride;
		}
		auto operator<=>(const GPUBufferDescriptor&) const = default;

		static GPUBufferDescriptor Create(uint64_t count, uint64_t stride)
		{
			return GPUBufferDescriptor{ count, stride };
		}
	};

	// 缓冲对象进绑定面（csharp-bindings-namespace-alignment 7.1 / 用户 2026-11-10 裁定）：
	// 后端直建缓冲的生命周期跟随后端（`shared_ptr`），图内 `AllocBuffer` 做不到跨图复用。
	CA_BIND()
	class GPUBuffer
	{
	public:
		virtual GPUBufferDescriptor const& GetDescriptor() const = 0;
		uint32_t ShaderStride() const;
		virtual void SetName(castl::string const& name) = 0;
		virtual castl::string const& GetName() const = 0;
		friend GPUResourceOwnership<EBufferUsageFlags> const& ResourceOwnership(GPUBuffer const& resource)
		{
			return resource.m_ResourceOwnership;
		}
	private:
		friend class CRenderBackend;
		friend class GPUGraph;
		friend void ValidateShaderBuffer(void const*, ShaderLayoutRef const&, uint64_t, BufferHandle const&, GPUGraph const*);
		struct ShaderLayout;
		std::shared_ptr<ShaderLayout const> shaderLayout_;
		GPUResourceOwnership<EBufferUsageFlags> m_ResourceOwnership;
	};
}
