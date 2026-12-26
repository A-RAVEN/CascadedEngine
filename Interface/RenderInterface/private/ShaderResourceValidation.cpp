#include "ShaderResourceValidation.h"
#include <CRenderBackend.h>
#include <GPUGraph.h>
#include <ShaderLayoutContract.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace graphics_backend
{
	namespace tl = ShaderCompilerSlang::target_layout;

	struct GPUBuffer::ShaderLayout
	{
		// A frame may keep the allocation even if this pass never submits.
		// Retain immutable layout metadata, leaving program retention to the
		// recorded blocks and the submitted passes that actually use them.
		ShaderLayoutRef field;
		std::weak_ptr<ShaderLibraryGeneration const> generation;
		ShaderRecordingContext context;
		CRenderBackend const* owner;
	};

	namespace
	{
		using ShaderCompilerSlang::target_layout::Node;

		struct Binding
		{
			Node const& field;
			std::string_view resource;

			[[noreturn]] void Fail(std::string const& reason) const
			{
				throw std::invalid_argument(field.path + ": resource '" +
					std::string(resource.empty() ? "<unnamed>" : resource) + "': " + reason);
			}

			bool Writable() const
			{
				if (field.access == "read") return false;
				if (field.access == "readWrite" || field.access == "write") return true;
				Fail("unsupported access " + field.access);
			}

			template<class Resource, class Flags>
			void CheckOwnership(Resource const& value, void const* owner, Flags required) const
			{
				auto const& ownership = ResourceOwnership(value);
				if (!ownership.IsOwnedBy(owner)) Fail("different or expired backend owner");
				if (!ownership.Usage().HasAll(required)) Fail("incompatible resource usage");
			}
		};

		ShaderLayoutRef BufferField(ShaderParameters* parameters, cacore::NameHash const& key)
		{
			if (!parameters) throw std::invalid_argument("Missing shader buffer layout");
			auto field = parameters->Field(key.Get()).Layout();
			auto const& n = field.Root();
			auto const& nodes = field.layout->nodes;
			if (n.kind != "resource" || n.resource != "structuredBuffer" ||
				!n.elementStride || n.elementStride > UINT32_MAX ||
				field.node + 1 >= nodes.size() || nodes[field.node + 1].parent != field.node ||
				!nodes[field.node + 1].size || nodes[field.node + 1].size > n.elementStride)
				throw std::invalid_argument(n.path + ": invalid structured buffer layout");
			return field;
		}

		// Describe() omits nominal names for structural block compatibility.
		// A typed buffer must also preserve the names of nested record types.
		tl::Contract RecordContract(tl::Layout const& layout, uint64_t node)
		{
			auto result = tl::Describe(layout, node);
			tl::wire::Encoder names{result.physical};
			for (auto i = node; i < layout.nodes.size(); ++i)
			{
				auto const& n = layout.nodes[i];
				if (i != node && (n.parent == tl::missing || n.parent < node)) break;
				if (n.kind == "struct") names.Write(n.typeName);
			}
			return result;
		}

		// GPUTextureView uses zero and UINT32_MAX for all remaining subresources.
		// Check before Sanitize(), which would clamp bad caller input to a valid range.
		uint32_t ViewCount(Binding const& binding, uint32_t base, uint32_t count, uint32_t total)
		{
			if (base >= total) binding.Fail("view base out of range");
			if (count == 0 || count == UINT32_MAX) return total - base;
			if (count > total - base) binding.Fail("view count out of range");
			return count;
		}

		// Shape is the SlangResourceShape value serialized in target layout v1.
		// Keep the runtime independent of the compiler SDK.
		uint64_t TextureShape(Binding const& binding, GPUTextureDescriptor const& desc, bool supportsVolumeViews)
		{
			constexpr uint64_t arrayFlag = 0x40, multisampleFlag = 0x80;
			auto ms = desc.samples == EMultiSampleCount::e1 ? 0 : multisampleFlag;
			switch (desc.textureType)
			{
			case ETextureType::e1D:
				if (!ms && desc.layers == 1 && desc.height == 1) return 1;
				break;
			case ETextureType::e2D:
				if (desc.layers == 1) return 2 | ms;
				break;
			case ETextureType::e2DArray: return 2 | arrayFlag | ms;
			case ETextureType::e3D:
				if (!ms && desc.layers && (desc.layers == 1 || supportsVolumeViews)) return 3;
				break;
			case ETextureType::eCubeMap:
				if (!ms && desc.layers == 6 && desc.width == desc.height) return 4;
				break;
			}
			binding.Fail("invalid texture view shape");
		}
	}

	bool ShaderStruct::MatchesBufferLayout(cacore::NameHash const& key, void const* contract, uint64_t size) const
	{
		if (!contract || size < 8) return false;
		auto field = BufferField(parameters_.get(), key);
		auto bytes = RecordContract(*field.layout, field.node + 1).physical;
		tl::wire::Bytes prefix;
		tl::wire::Encoder{prefix}.Write(field.Root().elementStride);
		return size - 8 == bytes.size() && !std::memcmp(contract, prefix.data(), 8) &&
			!std::memcmp(static_cast<unsigned char const*>(contract) + 8, bytes.data(), bytes.size());
	}

	uint32_t GPUBuffer::ShaderStride() const
	{
		return shaderLayout_ ? static_cast<uint32_t>(shaderLayout_->field.Root().elementStride) : 0;
	}

	void GPUGraph::CheckShaderUpload(GPUBuffer const& buffer) const
	{
		auto const& identity = buffer.shaderLayout_;
		if (!identity || !ResourceOwnership(buffer).IsOwnedBy(identity->owner))
			throw std::invalid_argument("Missing or expired shader buffer identity");
		auto const& field = identity->field;
		auto version = identity->generation.lock();
		if (!version || !version->Current() || (associated_ && !version->BelongsTo(source_)))
			throw std::invalid_argument(field.Root().path + ": stale or foreign shader buffer");
		for (auto const& [name, selected] : selected_)
			if (!selected->BelongsTo(identity->context) || (name == field.library && selected != version))
				throw std::invalid_argument(field.Root().path + ": conflicting recording context or version");
		if (associated_) return;
		// Legacy graphs can already contain captured programs without an
		// explicit selection. Preserve old generations from the same instance.
		auto checkOwner = [&](RecordedParameters const& record) {
			auto const& program = record.RecordedProgram();
			if (program && !program->BelongsTo(identity->context))
				throw std::invalid_argument(field.Root().path + ": foreign recorded shader program");
		};
		for (auto const& pass : m_RenderPasses)
			for (auto const& batch : pass.GetDrawCallBatches()) checkOwner(batch);
		for (auto const& pass : m_ComputePasses)
			for (auto const& dispatch : pass.dispatchs) checkOwner(dispatch);
	}

	void* GPUGraph::ReserveShaderUpload(castl::shared_ptr<GPUBuffer> const& buffer, uint64_t count, uint64_t first)
	{
		std::lock_guard lock(mutex_);
		if (pending_.data) throw std::logic_error("A shader upload is already pending");
		if (!buffer) throw std::invalid_argument("Missing shader buffer");
		CheckShaderUpload(*buffer);
		auto const& desc = buffer->GetDescriptor();
		if (desc.stride != buffer->ShaderStride() || !desc.count || desc.count > SIZE_MAX / desc.stride ||
			first > desc.count || count > desc.count - first)
			throw std::out_of_range("Shader upload outside buffer capacity");
		if (!count) return nullptr;
		auto size = count * desc.stride;
		pending_ = {buffer, std::make_shared<unsigned char[]>(size), first * desc.stride, size, std::this_thread::get_id()};
		return pending_.data.get();
	}

	uint64_t GPUGraph::PendingUploadBytes() const
	{
		std::lock_guard lock(mutex_);
		return pending_.size;
	}

	void GPUGraph::FinishShaderUpload(bool commit)
	{
		std::lock_guard lock(mutex_);
		if (!pending_.data && !commit) return;
		if (!pending_.data || pending_.thread != std::this_thread::get_id())
			throw std::logic_error("No shader upload pending on this thread");
		if (pending_.inWriter) throw std::logic_error("Cannot finish inside a shader writer");
		// Take ownership before anything that may throw. Publication is either
		// one insertion into an existing batch, or an entire new transfer stage.
		auto upload = std::exchange(pending_, Reservation{});
		if (!commit) return;
		CheckShaderUpload(*upload.buffer);
		auto ref = GPUDataTransfers::DataReference::Create(upload.data.get(), 0, upload.offset, upload.size, false);
		ref.storage = std::move(upload.data);
		auto entry = castl::make_pair(BufferHandle(upload.buffer), std::move(ref));
		if (NeedsTransferStage())
		{
			GPUDataTransfers transfer;
			transfer.m_BufferDataUploads.push_back(std::move(entry));
			AppendStage(EGraphStageType::eTransferPass, m_DataTransfers, std::move(transfer));
		}
		else m_DataTransfers.back().m_BufferDataUploads.push_back(std::move(entry));
		if (!associated_) BeginRecording(upload.buffer->shaderLayout_->context);
	}

	castl::shared_ptr<GPUBuffer> CRenderBackend::CreateShaderBuffer(castl::shared_ptr<ShaderStruct> const& block,
		cacore::NameHash const& key, uint64_t count)
	{
		auto* mounts = dynamic_cast<IShaderLibraryMounts*>(this);
		if (!mounts || !block || !block->Parameters() || !mounts->IsCurrent(block->Parameters()->Layout()))
			throw std::invalid_argument("Missing, foreign or stale shader block");
		auto field = BufferField(block->Parameters(), key);
		auto const& n = field.Root();
		Binding binding{n, key.Get()};
		if (field.generation != block->Version() || !mounts->IsCurrent(field))
			binding.Fail("foreign or stale shader layout");
		if (!count || count > UINT32_MAX || count > SIZE_MAX / n.elementStride)
			binding.Fail("invalid shader buffer capacity");
		EBufferUsageFlags flags(EBufferUsage::eStructuredBuffer);
		flags |= EBufferUsage::eDataDst;
		if (binding.Writable()) flags |= EBufferUsage::eUnorderedAccess;
		auto descriptor = GPUBufferDescriptor::Create(count, n.elementStride);
		auto buffer = CreateGPUBuffer(descriptor, flags);
		if (!buffer || buffer->GetDescriptor() != descriptor || !mounts->IsCurrent(field))
			binding.Fail("shader buffer allocation failed or layout changed");
		binding.CheckOwnership(*buffer, this, flags);
		std::weak_ptr<ShaderLibraryGeneration const> generation = field.generation;
		field.generation.reset();
		buffer->shaderLayout_ = std::make_shared<GPUBuffer::ShaderLayout>(
			GPUBuffer::ShaderLayout{std::move(field), generation, mounts->RecordingContext(), this});
		return buffer;
	}

	void ValidateShaderBuffer(void const* owner, ShaderLayoutRef const& layout, uint64_t node,
		BufferHandle const& buffer, GPUGraph const* graph)
	{
		auto const& n = layout.layout->nodes.at(node);
		ValidateShaderBuffer(owner, n, buffer, graph);
		auto external = buffer.GetExternalManagedBuffer();
		if (!external || !external->shaderLayout_) return;
		Binding binding{n, external->GetName()};
		auto const& source = external->shaderLayout_->field;
		// Frozen graphs may still execute their own generation after a reload.
		auto version = external->shaderLayout_->generation.lock();
		if (!version || version != layout.generation || (!graph && !version->Current()))
			binding.Fail("stale or foreign shader buffer generation");
		if (source.layout == layout.layout && source.node == node) return;
		if (node + 1 >= layout.layout->nodes.size() || layout.layout->nodes[node + 1].parent != node)
			binding.Fail("missing structured buffer element layout");
		auto a = RecordContract(*source.layout, source.node + 1);
		auto b = RecordContract(*layout.layout, node + 1);
		if (a.logical != b.logical || a.physical != b.physical)
			binding.Fail("incompatible shader buffer element layout");
	}

	void ValidateShaderBuffer(void const* owner, Node const& field, BufferHandle const& buffer, GPUGraph const* graph)
	{
		auto external = buffer.GetExternalManagedBuffer();
		Binding binding{field, external ? std::string_view(external->GetName()) : buffer.GetName()};
		if (field.kind != "resource" || field.resource != "structuredBuffer")
			binding.Fail("expected a structured buffer field");
		bool write = binding.Writable();
		GPUBufferDescriptor const* desc;
		if (buffer.GetType() == BufferHandle::BufferType::Internal)
		{
			if (binding.resource.empty()) binding.Fail("empty buffer key");
			if (!graph) return;
			desc = graph->GetBufferManager().FindDescriptor(buffer.GetKey());
			if (!desc) binding.Fail("missing buffer allocation in this graph");
		}
		else
		{
			if (!external) binding.Fail("invalid buffer handle");
			EBufferUsageFlags required(EBufferUsage::eStructuredBuffer);
			if (write) required |= EBufferUsage::eUnorderedAccess;
			binding.CheckOwnership(*external, owner, required);
			desc = &external->GetDescriptor();
		}
		if (!desc->count || desc->count > UINT32_MAX || !desc->stride || desc->stride > UINT32_MAX)
			binding.Fail("invalid buffer element count or stride");
		if (desc->stride != field.elementStride)
			binding.Fail("expected stride " + std::to_string(field.elementStride) +
				", got " + std::to_string(desc->stride));
	}

	void ValidateShaderImage(void const* owner, Node const& field, ImageHandle const& image,
		GPUTextureView const& view, GPUGraph const* graph,
		bool supportsVolumeViews, bool supportsSlicedVolumeUAVViews)
	{
		auto external = image.GetExternalManagedTexture();
		auto window = image.GetWindowHandle();
		Binding binding{field, external ? std::string_view(external->GetName()) :
			window ? std::string_view("<backbuffer>") : image.GetName()};
		if (field.kind != "resource" || field.resource != "texture") binding.Fail("expected a texture field");
		bool write = binding.Writable();
		ETextureAccessTypeFlags required(write ? ETextureAccessType::eUnorderedAccess : ETextureAccessType::eSampled);
		auto const& swizzle = view.swizzle;
		if (swizzle.r > EColorChannel::eA || swizzle.g > EColorChannel::eA ||
			swizzle.b > EColorChannel::eA || swizzle.a > EColorChannel::eA ||
			(write && swizzle != GPUTextureSwizzle::Create()))
			binding.Fail("invalid view swizzle");
		if (view.aspect > ETextureAspect::eStencil) binding.Fail("invalid view aspect");
		GPUTextureDescriptor const* desc;
		if (image.GetType() == ImageHandle::ImageType::Internal)
		{
			if (binding.resource.empty()) binding.Fail("empty texture key");
			if (!graph) return;
			desc = graph->GetImageManager().FindDescriptor(image.GetKey());
			if (!desc) binding.Fail("missing texture allocation in this graph");
		}
		else if (external)
		{
			binding.CheckOwnership(*external, owner, required);
			desc = &external->GetDescriptor();
		}
		else if (window)
		{
			binding.CheckOwnership(*window, owner, required);
			if (!window->IsValid()) binding.Fail("invalid window");
			desc = &window->GetBackbufferDescriptor();
		}
		else binding.Fail("invalid image handle");

		auto largest = (std::max)(desc->width, desc->height);
		if (desc->textureType == ETextureType::e3D) largest = (std::max)(largest, desc->layers);
		if (!desc->width || !desc->height || desc->samples > EMultiSampleCount::e64 ||
			desc->mipLevels > std::bit_width(largest) ||
			(desc->samples != EMultiSampleCount::e1 && desc->mipLevels != 1) ||
			TextureShape(binding, *desc, supportsVolumeViews) != field.shape)
			binding.Fail("incompatible texture view shape");
		auto levels = ViewCount(binding, view.baseMip, view.mipCount, desc->mipLevels);
		if (desc->textureType == ETextureType::e3D)
		{
			auto volume = view;
			if (!ResolveVolumeShaderView(*desc, write, volume)) binding.Fail("invalid volume view range");
			uint32_t const mipDepth = volume.baseMip < 32u ? (std::max)(1u, desc->layers >> volume.baseMip) : 1u;
			if (write && !supportsSlicedVolumeUAVViews && (volume.baseLayer != 0u || volume.layerCount != mipDepth))
				binding.Fail("backend lacks sliced 3D storage view support");
		}
		else
		{
			auto layers = ViewCount(binding, view.baseLayer, view.layerCount, desc->layers);
			if (desc->textureType == ETextureType::eCubeMap && layers != 6) binding.Fail("incomplete cube view");
		}
		bool depth = FormatHasDepth(desc->format);
		bool stencil = view.aspect == ETextureAspect::eStencil;
		if ((stencil && !FormatHasStencil(desc->format)) || (view.aspect == ETextureAspect::eDepth && !depth))
			binding.Fail("incompatible view aspect");
		if (write && (depth || levels != 1 || desc->samples != EMultiSampleCount::e1))
			binding.Fail("invalid writable view");
		// Missing color channels are legal for sampled views (e.g. a single-channel font atlas).
		if (stencil || IsUintFormat(desc->format))
		{
			if (field.scalar != "uint32") binding.Fail("expected unsigned texture view");
		}
		else if (IsIntFormat(desc->format))
		{
			if (field.scalar != "int32") binding.Fail("expected signed texture view");
		}
		else if ((!IsFloatFormat(desc->format) && !depth) || (field.scalar != "float32" && field.scalar != "float16"))
			binding.Fail("incompatible texture view format");
	}
}
