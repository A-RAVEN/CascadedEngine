#pragma once
// 绑定标注宏（CA_BIND / CA_BIND_INSTANTIATE）：这个头自己也进绑定面（2.2）。
#include <CodeGenMeta.h>
#include <BindingContracts.h>
#include <iostream>
#include <ShaderLibraryMount.h>
#include "ShaderParameters.h"
#include "ShaderResourceHandle.h"
#include "ShaderBindingBuilder.h"
#include "TextureSampler.h"
#include <CASTL/CAVector.h>
#include <CASTL/CAUnorderedMap.h>
//#include <CASTL/CAPair.h>

namespace graphics_backend
{
	// 12 字节三分量浮点值（csharp-native-direct-binding 2.2 / design D9）：着色器 uniform 里的
	// `float3` 字段就是 12 字节，`SetValue<T>` 需要的具体形态由这个公开值类型给出 —— 只是新增一个
	// **值类型**，不改任何既有签名、不新增任何原生方法。
	struct float3
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};

	class ShaderBlockOwner
	{
		template<class> friend class ShaderLibraryMounts;
	protected:
		ShaderBlockOwner() = default;
		ShaderBlockOwner(ShaderBlockOwner const&) = delete;
		ShaderBlockOwner& operator=(ShaderBlockOwner const&) = delete;
		ShaderBlockOwner(ShaderBlockOwner&&) = delete;
		ShaderBlockOwner& operator=(ShaderBlockOwner&&) = delete;
		virtual castl::shared_ptr<ShaderStruct> CloneBlock(ShaderChildSnapshot const& capture) const = 0;
		virtual bool SupportsVolumeShaderViews() const { return false; }
		virtual bool SupportsSlicedVolumeUAVViews() const { return SupportsVolumeShaderViews(); }
		void RequireMutable() const
		{
			if (frozen_) throw std::invalid_argument("Cannot modify a shader snapshot");
		}
		std::unique_ptr<ShaderParameters> parameters_;
	private:
		friend class ShaderStruct;
		bool frozen_ = false;
		void SetShaderOwner(void const* device, std::string library, ShaderLayoutRef layout, ShaderLibraryVersion version)
		{
			RequireMutable();
			device_ = device;
			library_ = std::move(library);
			version_ = layout ? layout.generation : std::move(version);
			if (layout) parameters_ = std::make_unique<ShaderParameters>(device, std::move(layout),
				SupportsVolumeShaderViews(), SupportsSlicedVolumeUAVViews());
		}
	public:
		bool IsFrozen() const { return frozen_; }
		ShaderLibraryVersion const& Version() const { return version_; }
		ShaderParameters* Parameters() { return parameters_.get(); }
		ShaderParameters const* Parameters() const { return parameters_.get(); }
		bool CheckOwner(void const* device, std::string const& library, std::string_view block) const
		{
			if (device == device_ && library == library_) return true;
			std::cerr << "Shader block " << block << " expected library " << library << ", actual " << library_ << '\n';
			return false;
		}
	protected:
		void const* device_ = nullptr;
		std::string library_;
		ShaderLibraryVersion version_;
	};
	//Interface for setting shader arguments
	CA_BIND()
	class ShaderStruct : public ShaderBlockOwner
	{
	protected:
		virtual void SetValueInternal(cacore::NameHash const& name
			, void const* pValue
			, uint32_t sizeInBytes
			, uint32_t elementIndex) = 0;
		
		virtual void SetImageInternal(cacore::NameHash const& name
			, ImageHandle const& imageHandle, GPUTextureView const& view
			, uint32_t elementIndex) = 0;

		virtual void SetBufferInternal(cacore::NameHash const& name
			, BufferHandle const& bufferHandle
			, uint32_t elementIndex) = 0;

		virtual void SetSamplerInternal(cacore::NameHash const& name
			, TextureSamplerDescriptor const& samplerDesc
			, uint32_t elementIndex) = 0;

		virtual void SetStructInternal(cacore::NameHash const& name
			, castl::shared_ptr<ShaderStruct> const& subStruct
			, uint32_t elementIndex) = 0;


	public:
		// Capture ordinary data, views and resource ownership at the call site.
		// The caller serializes writes to the source until capture returns.
		castl::shared_ptr<ShaderStruct> Snapshot() const;
		bool MatchesBufferLayout(cacore::NameHash const& key, void const* contract, uint64_t size) const;

		template<typename T>
		ShaderStruct& SetValue(cacore::NameHash const& name, T const& value, uint32_t elementIndex = 0)
			requires (!std::is_same_v<T, ImageHandle> && !std::is_same_v<T, BufferHandle> && !std::is_same_v<T, TextureSamplerDescriptor>)
		{
			static_assert(!std::is_same_v<T, ImageHandle>);
			static_assert(!std::is_same_v<T, BufferHandle>);
			static_assert(!std::is_same_v<T, TextureSamplerDescriptor>);
			RequireMutable();
			if (auto* p = Parameters()) p->Field(name.Get(), elementIndex).Set(value);
			SetValueInternal(name, &value, sizeof(T), elementIndex);
			return *this;
		}

		ShaderStruct& SetImage(cacore::NameHash const& name
			, ImageHandle const& imageHandle, GPUTextureView const& view
			, uint32_t elementIndex = 0)
		{
			RequireMutable();
			if (auto* p = Parameters()) p->Field(name.Get(), elementIndex).SetImage(imageHandle, view);
			else if (!MatchesResourceOwner(imageHandle, device_))
				throw std::invalid_argument(name.string() + " invalid or foreign image owner");
			if (Parameters() && name.Get().starts_with("#")) return *this;
			SetImageInternal(name, imageHandle, view, elementIndex);
			return *this;
		}

		inline CA_BIND_SELF ShaderStruct& SetImage(cacore::NameHash const& name
			, castl::shared_ptr<GPUTexture> const& pImage
			, uint32_t elementIndex = 0)
		{
			RequireMutable();
			if (!pImage) throw std::invalid_argument(std::string(name.c_str()) + " null image");
			return SetImage(name, pImage, GPUTextureView::CreateDefaultForSampling(pImage->GetDescriptor().format), elementIndex);
		}

		ShaderStruct& SetBuffer(cacore::NameHash const& name
			, BufferHandle const& bufferHandle
			, uint32_t elementIndex = 0)
		{
			RequireMutable();
			if (auto* p = Parameters()) p->Field(name.Get(), elementIndex).SetBuffer(bufferHandle);
			else if (!MatchesResourceOwner(bufferHandle, device_))
				throw std::invalid_argument(name.string() + " invalid or foreign buffer owner");
			else if (auto buffer = bufferHandle.GetExternalManagedBuffer(); buffer && buffer->ShaderStride())
				throw std::invalid_argument("Missing shader layout for typed buffer");
			if (Parameters() && name.Get().starts_with("#")) return *this;
			SetBufferInternal(name, bufferHandle, elementIndex);
			return *this;
		}

		ShaderStruct& SetSampler(cacore::NameHash const& name
			, TextureSamplerDescriptor const& samplerDesc
			, uint32_t elementIndex = 0)
		{
			RequireMutable();
			if (auto* p = Parameters()) p->Field(name.Get(), elementIndex).SetSampler(samplerDesc);
			if (Parameters() && name.Get().starts_with("#")) return *this;
			SetSamplerInternal(name, samplerDesc, elementIndex);
			return *this;
		}

		ShaderStruct& SetStruct(cacore::NameHash const& name
			, castl::shared_ptr<ShaderStruct> const& subStruct
			, uint32_t elementIndex = 0)
		{
			RequireMutable();
			if (name.Get().starts_with("#")) throw std::invalid_argument("SetStruct requires a direct field name");
			if (!subStruct || subStruct->Version() != Version() || !subStruct->CheckOwner(device_, library_, name.Get()))
				throw std::invalid_argument(std::string(name.c_str()) + " null or foreign shader object");
			if (auto* p = Parameters())
			{
				auto dest = p->Field(name.Get(), elementIndex);
				auto const& type = dest.Type();
				auto* child = subStruct->Parameters();
				if (type.kind != "struct" || !child || type.typeName != subStruct->GetStructTypeName().c_str())
					throw std::invalid_argument(type.path + " incompatible subobject");
				auto ref = p->Layout();
				ref.node = size_t(&type - ref.layout->nodes.data());
				child->CheckUse(ref);
				p->SetChild(dest, subStruct);
			}
			SetStructInternal(name, subStruct, elementIndex);
			return *this;
		}

		void ValidateComplete() const;
		void WriteLogical(cacore::NameHash const& path, cacore::NameHash const& scalar, void const* data, uint64_t size);
		uint64_t ReadLogical(cacore::NameHash const& path, cacore::NameHash const& scalar, uint32_t component) const;

		float ReadFloat(cacore::NameHash const& name, uint32_t elementIndex = 0) const
		{
			if (!Parameters()) throw std::invalid_argument("Missing shader layout. Reimport the shader library.");
			return parameters_->Field(name.Get(), elementIndex).Read<float>();
		}

		// A generation is meaningful only within the same backend and library.
		// Legacy blocks without a target layout have no typed writer.
		uint64_t GetLayoutGeneration() const
		{
			return Parameters() && Version() ? Version()->id : 0;
		}

		uint32_t GetBufferStride(cacore::NameHash const& name) const
		{
			if (!Parameters()) throw std::invalid_argument("Missing shader layout. Reimport the shader library.");
			auto const& n = parameters_->Field(name.Get()).Type();
			if (n.resource != "structuredBuffer" || n.elementStride > UINT32_MAX)
				throw std::invalid_argument(n.path + " invalid structured buffer stride");
			return static_cast<uint32_t>(n.elementStride);
		}

		virtual cacore::NameHash const& GetStructTypeName() const = 0;
	};
	// uint32_t must cross the bridge without implicit conversion to float.
	CA_BIND_INSTANTIATE(SetValue, float3, float, uint32_t)
	// 返回位置的包装值（`NameHash const&`）本批只定义入参方向 ⇒ 显式排除（诊断用，脚本不需要）。
	CA_BIND_SKIP(GetStructTypeName, "本轮未实现：返回位置的包装值（NameHash const&）只定义入参方向")
}
