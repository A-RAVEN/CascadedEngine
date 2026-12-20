#pragma once
#include "Common.h"
#include "ExternalTexture.h"
#include "CCommandList.h"
#include "ShaderArgList.h"
#include "CPipelineStateObject.h"
#include "ShaderProvider.h"
#include "ShaderResourceHandle.h"
#include <CodeGenMeta.h>
#include <BindingContracts.h>
#include <DebugUtils.h>
#include <CASTL/CAFunctional.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAMap.h>
#include <CASTL/CADeque.h>
#include <ShaderStruct.h>
#include <CASTL/CAStringView.h>
#include <CVertexInputDescriptor.h>
#include <utility>
#include <mutex>
#include <thread>
#include <span>
#include <type_traits>
#include <map>
#include <algorithm>

namespace graphics_backend
{
	template<class T> class ShaderBuffer;
	namespace detail
	{
		struct GraphRecordTransfer;

		template<class T>
		consteval bool ContainsShaderRecord()
		{
			using U = std::remove_cvref_t<T>;
			if constexpr (requires { typename U::ShaderRecord; }) return true;
			else if constexpr (std::is_array_v<U>) return ContainsShaderRecord<std::remove_extent_t<U>>();
			else if constexpr (requires { typename U::value_type; std::declval<U const&>().data(); })
			{
				if constexpr (!std::is_same_v<typename U::value_type, U>)
					return ContainsShaderRecord<typename U::value_type>();
			}
			return false;
		}

		template<class T>
		concept ByteUploadContainer = requires(T const& values) {
			values.data();
			values.size();
			values[0];
		} && (!ContainsShaderRecord<decltype(*std::declval<T const&>().data())>());
	}
	//using VertexInputBufferMap = castl::unordered_map<cacore::HashObj<VertexInputsDescriptor>, BufferHandle>;
	using ShaderStructDic = castl::unordered_map<cacore::NameHash, castl::shared_ptr<ShaderStruct>>;

	// Keep the public source dictionary for record inspection and for the
	// field-based decoder. Consumers must use the immutable execution table.
	class RecordedParameters
	{
		using Name = cacore::NameHash;
		using Block = castl::shared_ptr<ShaderStruct>;
		struct Capture
		{
			ShaderStructDic values;
			castl::unordered_map<Name, castl::weak_ptr<ShaderStruct>> sources;
			bool Matches(Name const& name, Block const& block) const
			{
				auto it = sources.find(name);
				return block && it != sources.end() && it->second.lock() == block;
			}
			void Put(Name const& name, Block const& block)
			{
				if (!block) throw std::invalid_argument("Null shader parameter");
				if (auto const& version = block->Version(); version && !version->WasPublished())
					throw std::invalid_argument(version->name + " unpublished shader parameter");
				values[name] = block->IsFrozen() ? block : block->Snapshot();
				sources[name] = block;
			}
		};
		std::shared_ptr<Capture const> captured_;
		ShaderLibraryVersion program_;
		friend class ShaderSubmission;
		friend class GPUGraph;
		friend class RenderPass;
		friend class ComputeBatch;
		friend struct detail::GraphRecordTransfer;

		// Copies of a child propagate its immutable table. Reconcile only
		// direct writes to public dictionaries at the first append boundary.
		void CaptureDirect(ShaderStructDic const& sources)
		{
			if (sources.empty()) { captured_.reset(); return; }
			if (captured_ && sources.size() == captured_->values.size() &&
				std::all_of(sources.begin(), sources.end(), [&](auto const& item) {
					return captured_->Matches(item.first, item.second);
				})) return;
			auto next = std::make_shared<Capture>();
			for (auto const& [name, block] : sources)
			{
				if (captured_ && captured_->Matches(name, block))
				{
					next->values[name] = captured_->values.at(name);
					next->sources[name] = block;
				}
				else next->Put(name, block);
			}
			captured_ = std::move(next);
		}
	protected:
		void CaptureParameter(ShaderStructDic& sources, Name const& name, Block const& block)
		{
			auto next = captured_ ? std::make_shared<Capture>(*captured_) : std::make_shared<Capture>();
			next->Put(name, block);
			sources[name] = block;
			captured_ = std::move(next);
		}
	public:
		ShaderStructDic const& FrozenParameters() const
		{
			static ShaderStructDic const empty;
			return captured_ ? captured_->values : empty;
		}
		ShaderLibraryVersion const& RecordedProgram() const { return program_; }
	};
#pragma region Upload Data Holder
	struct UploadDataHolder
	{
		castl::vector<uint8_t> m_Data;
		uint64_t AddData(void const* pData, uint64_t byteSize)
		{
			uint64_t startPos = m_Data.size();
			if (byteSize > 0)
			{
				m_Data.resize(startPos + byteSize);
				memcpy(&m_Data[startPos], pData, byteSize);
			}
			return startPos;
		}
		void const* GetPtr(uint64_t index) const
		{
			return &m_Data[index];
		}
		void Clear()
		{
			m_Data.clear();
		}
	};
#pragma endregion

#pragma region Render Pass And DrawCalls
	struct PipelineDescData
	{
		//IShaderSet const* m_ShaderSet;
		ShaderInfo m_ShaderInfo;
		cacore::HashObj<CPipelineStateObject> m_PipelineStates;
		cacore::HashObj<InputAssemblyStates> m_InputAssemblyStates;
		cacore::HashObj<RectSate> m_Viewport;
		cacore::HashObj<RectSate> m_Scissor;
		//TODO: Do Not Expose This
		static PipelineDescData CombindDescData(PipelineDescData const& parent, PipelineDescData const& child)
		{
			PipelineDescData newDescData{};
			newDescData.m_Viewport = child.m_Viewport.Valid() ? child.m_Viewport : parent.m_Viewport;
			newDescData.m_Scissor = child.m_Scissor.Valid() ? child.m_Scissor : parent.m_Scissor;
			newDescData.m_ShaderInfo = child.m_ShaderInfo.isValid() ? child.m_ShaderInfo : parent.m_ShaderInfo;
			newDescData.m_PipelineStates = child.m_PipelineStates.Valid() ? child.m_PipelineStates : parent.m_PipelineStates;
			newDescData.m_InputAssemblyStates = child.m_InputAssemblyStates.Valid() ? child.m_InputAssemblyStates : parent.m_InputAssemblyStates;
			return newDescData;
		}
	};

	struct IndexBufferData
	{
		BufferHandle indexBufferHandle;
		EIndexBufferType indexBufferType = EIndexBufferType::e16;
		uint32_t indexBufferOffset = 0;
		IndexBufferData const& Select(IndexBufferData const& other)
		{
			if (indexBufferHandle.IsValid())
				return *this;
			return other;
		}
		bool IsValid() const { return indexBufferHandle.IsValid(); }
	};

	// 也是哈希键（`HashObj<ViewRectData>`，D3D12 的 GPUGraphExecutor 里按视图矩形查表）。
	// 它的哈希特化由 CodeGen 生成（生成物在本文件末尾 include）：解析这个头曾经过不了工具的保真门，
	// 那件事已经修掉，所以这一条不再手写。
	CA_REFLECT(serializable)
	struct ViewRectData
	{
		int x;
		int y;
		int width;
		int height;
		auto operator<=> (const ViewRectData&) const = default;
		static ViewRectData Zeros()
		{
			return { 0, 0, 0, 0 };
		}
	};

	class DrawCall
	{
		// 序列化块要按字段名读写私有成员（csharp-native-direct-binding 2.2 / design D11）：
		// 加一条生成器友元，不改任何签名、不新增成员。
		CA_CODEGEN_FRIEND(DrawCall);

	public:
		struct DrawInfo
		{
			bool drawIndexed = false;

			uint32_t indexOffset = 0;
			uint32_t indexCount = 0;

			uint32_t vertexOffset = 0;
			uint32_t vertexCount = 0;

			uint32_t firstInstanceID = 0;
			uint32_t instanceCount = 0;
		};

		static DrawCall New()
		{
			return {};
		}

		inline DrawCall& SetVertexBuffer(cacore::NameHash const& name, BufferHandle const& bufferHandle)
		{
			m_BoundVertexBuffers[name] = bufferHandle;
			return *this;
		}
		inline DrawCall& SetIndexBuffer(EIndexBufferType indexBufferType, BufferHandle const& bufferHandle, uint32_t byteOffset = 0)
		{
			m_IndexBufferData = { bufferHandle, indexBufferType, byteOffset };
			return *this;
		}
		inline DrawCall& DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t indexOffset = 0, uint32_t vertexOffset = 0, uint32_t firstInstance = 0)
		{
			m_DrawInfo = DrawInfo{ true, indexOffset, indexCount, vertexOffset, 0, firstInstance, instanceCount };
			return *this;
		}
		inline DrawCall& Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t vertexOffset = 0, uint32_t firstInstance = 0)
		{
			m_DrawInfo = DrawInfo{ false, 0, 0, vertexOffset, vertexCount, firstInstance, instanceCount };
			return *this;
		}

		inline DrawCall& ViewPort(int x, int y, int width, int height)
		{
			m_ViewPort = ViewRectData{ x, y, width, height };
			return *this;
		}

		inline DrawCall& Scissor(int x, int y, int width, int height)
		{
			m_Sissor = ViewRectData{ x, y, width, height };
			return *this;
		}

		DrawInfo const& GetDrawInfo() const { return m_DrawInfo; }
		IndexBufferData const& GetIndexBuffer() const { return m_IndexBufferData; }
		castl::unordered_map<cacore::NameHash, BufferHandle> const& GetVertexBuffers() const { return m_BoundVertexBuffers; }
		cacore::HashObj<ViewRectData> const& GetViewPort() const { return m_ViewPort; }
		cacore::HashObj<ViewRectData> const& GetScissor() const { return m_Sissor; }
	private:
		//PipelineDescData m_PipelineStateDesc;
		castl::unordered_map<cacore::NameHash, BufferHandle> m_BoundVertexBuffers;
		IndexBufferData m_IndexBufferData;
		DrawInfo m_DrawInfo;
		cacore::HashObj<ViewRectData> m_ViewPort;
		cacore::HashObj<ViewRectData> m_Sissor;
	};

	class DrawCallBatch : public RecordedParameters
	{
		CA_CODEGEN_FRIEND(DrawCallBatch);

	public:
		using VertexInputDescMap = castl::unordered_map<cacore::NameHash, cacore::HashObj<VertexInputsDescriptor>>;
		static DrawCallBatch New()
		{
			return {};
		}

		//PSO
		PipelineDescData pipelineStateDesc;
		//Draw Calls
		castl::vector<DrawCall> m_DrawCalls;
		ShaderStructDic shaderStructs;
		VertexInputDescMap m_VertexInputDescs;
		cacore::HashObj<ViewRectData> m_ViewPort;
		cacore::HashObj<ViewRectData> m_Sissor;

		PipelineDescData const& GetPipelineStates() const
		{
			return pipelineStateDesc;
		}

		inline DrawCallBatch& SetPipelineState(const CPipelineStateObject& pipelineState)
		{
			pipelineStateDesc.m_PipelineStates = pipelineState;
			return *this;
		}

		inline DrawCallBatch& SetInputAssemblyStates(InputAssemblyStates assemblyStates)
		{
			pipelineStateDesc.m_InputAssemblyStates = assemblyStates;
			return *this;
		}

		inline DrawCallBatch& SetShaderInfo(ShaderInfo const& shaderInfo)
		{
			pipelineStateDesc.m_ShaderInfo = shaderInfo;
			return *this;
		}

		inline DrawCallBatch& SetViewPort(ViewRectData const& viewport)
		{
			m_ViewPort = viewport;
			return *this;
		}

		inline DrawCallBatch& SetScissor(ViewRectData const& scissor)
		{
			m_Sissor = scissor;
			return *this;
		}

		inline DrawCallBatch& SetParam(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& shaderStruct)
		{
			CaptureParameter(shaderStructs, name, shaderStruct);
			return *this;
		}

		inline DrawCallBatch& VertexStream(cacore::NameHash const& name, cacore::HashObj<VertexInputsDescriptor> const& vertexInputDesc)
		{
			m_VertexInputDescs[name] = vertexInputDesc;
			return *this;
		}

		// Native storage hint only. This is not a recorded command or a draw limit.
		void ReserveDrawCalls(size_t count) { m_DrawCalls.reserve(count); }

		//inline DrawCallBatch& SetIndexBuffer(EIndexBufferType indexBufferType, BufferHandle const& bufferHandle, uint32_t byteOffset = 0);
		//inline DrawCallBatch& Draw(castl::function<void(CommandList&)> commandFunc);
		inline DrawCallBatch& DrawCall(DrawCall const& drawcall)
		{
			m_DrawCalls.push_back(drawcall);
			return *this;
		}
	};

	struct AttachmentConfig
	{
		EAttachmentLoadOp	loadOp;
		EAttachmentStoreOp	storeOp;
		GraphicsClearValue	clearValue;
		static AttachmentConfig Create(
			EAttachmentLoadOp loadOp = EAttachmentLoadOp::eLoad
			, EAttachmentStoreOp storeOp = EAttachmentStoreOp::eStore
			, GraphicsClearValue clearValue = GraphicsClearValue::ClearColor())
		{
			AttachmentConfig result{};
			result.loadOp = loadOp;
			result.storeOp = storeOp;
			result.clearValue = clearValue;
			return result;
		}
		static AttachmentConfig Clear(GraphicsClearValue const& clearValue = GraphicsClearValue::ClearColor()
			, EAttachmentStoreOp storeOp = EAttachmentStoreOp::eStore)
		{
			return Create(EAttachmentLoadOp::eClear, storeOp, clearValue);
		}
		static AttachmentConfig ClearDepthStencil(float depth = 1.0f, uint32_t stencil = 0
			, EAttachmentStoreOp storeOp = EAttachmentStoreOp::eStore)
		{
			return Create(EAttachmentLoadOp::eClear, storeOp, GraphicsClearValue::ClearDepthStencil(depth, stencil));
		}
	};

	class RenderPass : public RecordedParameters
	{
		CA_CODEGEN_FRIEND(RenderPass);
		friend struct detail::GraphRecordTransfer;

	public:
		//RenderPass() = default;
		static RenderPass New(ImageHandle const& color
			, AttachmentConfig const& colorAttachmentConfig = AttachmentConfig::Create())
		{
			RenderPass pass{};
			pass.m_Attachments = { color };
			pass.m_AttachmentConfigs = { colorAttachmentConfig };
			pass.SetPipelineState({});
			return pass;
		}
		static RenderPass New(castl::vector<ImageHandle> const& colors, ImageHandle const& depth)
		{
			RenderPass pass{};
			pass.m_Attachments = colors;
			pass.m_Attachments.push_back(depth);
			pass.m_AttachmentConfigs.resize(pass.m_Attachments.size());
			pass.m_HasDepthAttachment = true;
			castl::fill(pass.m_AttachmentConfigs.begin(), pass.m_AttachmentConfigs.end(), AttachmentConfig::Create());
			return pass;
		}
		static RenderPass New(castl::vector<ImageHandle> const& colors)
		{
			RenderPass pass{};
			pass.m_Attachments = colors;
			pass.m_AttachmentConfigs.resize(colors.size());
			castl::fill(pass.m_AttachmentConfigs.begin(), pass.m_AttachmentConfigs.end(), AttachmentConfig::Create());
			return pass;
		}
		static RenderPass New(ImageHandle const& color, ImageHandle const& depth
			, AttachmentConfig const& colorAttachmentConfig = AttachmentConfig::Create()
			, AttachmentConfig const& depthAttachmentConfig = AttachmentConfig::Create())
		{
			RenderPass pass{};
			pass.m_Attachments = { color, depth };
			pass.m_AttachmentConfigs = { colorAttachmentConfig, depthAttachmentConfig };
			pass.m_HasDepthAttachment = true;
			return pass;
		}

		RenderPass& Name(cacore::NameHash const& name)
		{
			m_Name = name;
			return *this;
		}

		inline RenderPass& SetAttachmentConfig(uint32_t index, AttachmentConfig const& attachmentConfig)
		{
			m_AttachmentConfigs[index] = attachmentConfig;
			return *this;
		}
		inline RenderPass& SetDepthAttachmentConfig(AttachmentConfig const& depthConfig)
		{
			if (HasDepthAttachment())
			{
				m_AttachmentConfigs[GetDepthAttachmentIndex()] = depthConfig;
			}
			return *this;
		}
		inline RenderPass& SetPipelineState(const CPipelineStateObject& pipelineState);
		inline RenderPass& SetParam(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& shaderStruct);
		inline RenderPass& SetInputAssemblyStates(InputAssemblyStates assemblyStates);
		inline RenderPass& SetShaderInfo(ShaderInfo const& shaderInfo);
		inline RenderPass& DrawCall(DrawCallBatch const& drawcall);
		inline RenderPass& Batch(DrawCallBatch const& drawcall);

		castl::vector<DrawCallBatch> const& GetDrawCallBatches() const { return m_DrawCallBatches; }
		castl::vector<ImageHandle> const& GetAttachments() const { return m_Attachments; }

		int GetDepthAttachmentIndex() const { return m_HasDepthAttachment ? m_Attachments.size() - 1 : -1; }

		uint32_t GetColorAttachmentCount() const
		{
			return m_HasDepthAttachment ? (m_Attachments.size() - 1) : m_Attachments.size();
		}

		bool HasDepthAttachment() const
		{
			return m_HasDepthAttachment;
		}

		AttachmentConfig const& GetAttachmentConfig(uint32_t attachmentID) const {
			return m_AttachmentConfigs[attachmentID];
		}

		PipelineDescData const& GetPipelineStates() const { return m_PipelineStates; }

		castl::unordered_map<cacore::NameHash, castl::shared_ptr<ShaderStruct>> const& GetShaderStructs() const { return shaderStructs; }

		cacore::NameHash const& GetName() const { return m_Name; }
	private:
		PipelineDescData m_PipelineStates{};
		ShaderStructDic shaderStructs{};
		castl::vector<AttachmentConfig> m_AttachmentConfigs;
		castl::vector<DrawCallBatch> m_DrawCallBatches;
		castl::vector<ImageHandle> m_Attachments;
		bool m_HasDepthAttachment = false;
		cacore::NameHash m_Name;
		friend class GPUGraph;
	};
#pragma endregion

#pragma region Compute Shader


	struct ComputeDispatch : public RecordedParameters
	{
		ShaderInfo m_ShaderInfo;
		castl::string kernelName;
		ShaderStructDic shaderStructs;
		uint32_t x;
		uint32_t y;
		uint32_t z;

		static ComputeDispatch New()
		{
			return {};
		}

		static ComputeDispatch Create(ShaderInfo const& shader, uint32_t x, uint32_t y, uint32_t z)
		{
			ComputeDispatch dispatchStruct{};
			dispatchStruct.m_ShaderInfo = shader;
			dispatchStruct.x = x;
			dispatchStruct.y = y;
			dispatchStruct.z = z;
			return dispatchStruct;
		}

		ComputeDispatch& SetShader(ShaderInfo const& shader)
		{
			m_ShaderInfo = shader;
			return *this;
		}

		ComputeDispatch& Dispatch(uint32_t x, uint32_t y, uint32_t z)
		{
			this->x = x;
			this->y = y;
			this->z = z;
			return *this;
		}

		ComputeDispatch& SetParam(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& shaderStruct)
		{
			CaptureParameter(shaderStructs, name, shaderStruct);
			return *this;
		}

	};


	class ComputeBatch : public RecordedParameters
	{
		CA_CODEGEN_FRIEND(ComputeBatch);

	public:

		static ComputeBatch New(bool asyncCompute = false)
		{
			ComputeBatch newBatch{};
			newBatch.asyncCompute = asyncCompute;
			return newBatch;
		}
		ShaderStructDic shaderStructs;
		//Dispatchs
		castl::vector<ComputeDispatch> dispatchs;
		bool asyncCompute;

		ComputeBatch& SetAsync(bool async)
		{
			asyncCompute = async;
			return *this;
		}

		ComputeBatch& SetParam(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& shaderStruct)
		{
			CaptureParameter(shaderStructs, name, shaderStruct);
			return *this;
		}

		ComputeBatch& Dispatch(ComputeDispatch const& dispatch)
		{
			auto record = dispatch;
			record.CaptureDirect(record.shaderStructs);
			dispatchs.push_back(std::move(record));
			return *this;
		}

		ComputeBatch& Dispatch(ShaderInfo const& shaderSet, castl::string_view const& kernelName, uint32_t x, uint32_t y, uint32_t z
			, ShaderStructDic const& shaderStructs = {})
		{
			bool valid = (shaderSet.isValid()) && (x > 0 && y > 0 && z > 0) && !kernelName.empty();
			CA_ASSERT(valid, "Invalid Compute Dispatch!");
			if (valid)
			{
				auto dispatch = ComputeDispatch::Create(shaderSet, x, y, z);
				dispatch.kernelName.assign(kernelName.data(), kernelName.size());
				dispatch.shaderStructs = shaderStructs;
				dispatch.CaptureDirect(dispatch.shaderStructs);
				dispatchs.push_back(castl::move(dispatch));
			}
			return *this;
		}
	private:
	};
#pragma endregion

#pragma region Finalize
	class FinalizePass
	{
		CA_CODEGEN_FRIEND(FinalizePass);

	public:
		bool isEmpty() const
		{
			return m_ImageUsages.empty() && m_PresentBackBuffers.empty();
		}
		castl::map<ImageHandle, ETextureAccessType> m_ImageUsages;
		castl::vector<ImageHandle> m_PresentBackBuffers;
	};

#pragma endregion

//#pragma region Barriers
//	class BarrierBatch
//	{
//	public:
//		static BarrierBatch New()
//		{
//			return {};
//		}
//		BarrierBatch& SetUsage(ImageHandle const& imageHandle, ETextureAccessType textureUsage)
//		{
//			m_ImageUsages[imageHandle] = textureUsage;
//			return *this;
//		}
//		castl::map<ImageHandle, ETextureAccessType> const& GetUsages() const
//		{
//			return m_ImageUsages;
//		}
//	private:
//		castl::map<ImageHandle, ETextureAccessType> m_ImageUsages;
//	};
//#pragma endregion

	struct ExternalTextureTransfer
	{
		ExternalTextureSource source;
		ImageHandle target;
		castl::shared_ptr<TextureRegionReadback> readback;

		ExternalTextureTransfer(ExternalTextureBorrow const& borrow, ImageHandle const& destination,
		                        castl::shared_ptr<TextureRegionReadback> region)
		    : source(borrow.m_Source), target(destination), readback(std::move(region)), lease(borrow.m_State) {}

		bool Claim() const
		{
			auto state = lease.lock();
			if (!state || state->owner != std::this_thread::get_id() || state->submitted)
				return false;
			state->submitted = true;
			if (!source.handle || source.kind != ExternalTextureHandleKind::D3D11TextureNT ||
			    !source.width || !source.height ||
			    (source.format != ETextureFormat::E_R8G8B8A8_UNORM && source.format != ETextureFormat::E_B8G8R8A8_UNORM))
				return false;

			if (target.IsValid())
			{
				auto image = target.GetExternalManagedTexture();
				if (!image || image->GetDescriptor() != GPUTextureDescriptor::Create(source.width, source.height, source.format))
					return false;
			}
			else if (!readback) return false;

			return !readback || (!readback->ready && readback->width && readback->x < source.width &&
			       readback->width <= source.width - readback->x && readback->y < source.height &&
			       readback->bytes.size() == uint64_t(readback->width) * 4);
		}

	private:
		castl::weak_ptr<ExternalTextureBorrow::State> lease;
	};

	struct GPUDataTransfers
	{
		struct DataReference
		{
			void const* pData;
			uint64_t dataIndex;
			uint64_t dstOffset;
			uint64_t dataSize;
			bool copied;
			// Graph-owned uploads keep their address across graph and stage copies.
			std::shared_ptr<unsigned char const[]> storage;
			static DataReference Create(void const* pData, uint64_t dataIndex, uint64_t dstOffset, uint64_t dataSize, bool copied)
			{
				DataReference result{ pData, dataIndex, dstOffset, dataSize, copied, {} };
				return result;
			}
		};
		castl::vector<ExternalTextureTransfer> m_ExternalTextureTransfers;
		castl::vector<castl::pair<ImageHandle, DataReference>> m_ImageDataUploads;
		castl::vector<castl::pair<BufferHandle, DataReference>> m_BufferDataUploads;
	};

	template <typename DescriptorType>
	class GraphResourceManager
	{
	public:
		void RegisterHandle(ResourceHandleKey const& handleKey, DescriptorType const& desc)
		{
			if (!handleKey.Valid())
				return;
			auto find = m_HandleNameToDesc.find(handleKey);
			if (find != m_HandleNameToDesc.end())
			{
				CA_LOG_ERR("handle {} already allocated!", handleKey->name.Get());
				return;
			};
			m_Descriptors.push_back(desc);
			m_HandleNameToDesc.insert(castl::make_pair(handleKey, m_Descriptors.size() - 1));
		}

		int32_t GetDescriptorIndex(ResourceHandleKey const& handleKey) const
		{
			if (!handleKey.Valid())
				return -1;
			auto find = m_HandleNameToDesc.find(handleKey);
			if (find == m_HandleNameToDesc.end())
			{
				CA_LOG_ERR_BREAK("handle {} not found!", handleKey->name.Get());
				return -1;
			};
			return find->second;
		}

		DescriptorType const* DescriptorIDToDescriptor(int32_t index) const
		{
			if (index < 0 || index >= m_Descriptors.size())
			{
				CA_LOG_ERR("DescriptorID {} out of range!", index);
				return nullptr;
			};
			return &m_Descriptors[index];
		}

		// A missing allocation is a validation result. The caller can report
		// both the shader field and the resource in a single diagnostic.
		DescriptorType const* FindDescriptor(ResourceHandleKey const& handleKey) const
		{
			if (!handleKey.Valid())
				return nullptr;
			auto find = m_HandleNameToDesc.find(handleKey);
			return find == m_HandleNameToDesc.end() ? nullptr : &m_Descriptors[find->second];
		}

		DescriptorType const* GetDescriptor(ResourceHandleKey const& handleKey) const
		{
			auto* result = FindDescriptor(handleKey);
			if (!result && handleKey.Valid())
				CA_LOG_ERR("handle {} not found!", handleKey->name.Get());
			return result;
		}

		castl::unordered_map<ResourceHandleKey, int32_t> const& GetHandleNameToDesc() const
		{
			return m_HandleNameToDesc;
		}

		void Foreach(castl::function<void(ResourceHandleKeyData const&, DescriptorType const&)> const& callback) const
		{
			for (auto& pair : m_HandleNameToDesc)
			{
				callback(pair.first.Get(), *DescriptorIDToDescriptor(pair.second));
			}
		}
	private:
		castl::unordered_map<ResourceHandleKey, int32_t> m_HandleNameToDesc;
		castl::vector<DescriptorType> m_Descriptors;
	};

	// Versions are runtime ownership, not serialized fields of ShaderInfo.
	// Once selected, a graph retains the same generation on every submission.
	class GraphShaderVersions
	{
		mutable std::mutex mutex_;
		mutable std::map<std::string, ShaderLibraryVersion> selected_;
		friend class CRenderBackend;
		friend class GPUGraph;
		// Hold the target and the uncommitted bytes separately from published
		// stages. The same lock protects the recording context and reservation.
		struct Reservation
		{
			castl::shared_ptr<GPUBuffer> buffer;
			std::shared_ptr<unsigned char[]> data;
			uint64_t offset = 0, size = 0;
			std::thread::id thread;
			bool inWriter = false;
		} pending_;
		ShaderRecordingContext source_;
		bool associated_ = false;
		void BeginRecording(ShaderRecordingContext source)
		{
			source_ = std::move(source);
			associated_ = true;
		}
	protected:
		ShaderLibraryVersion CaptureProgram(ShaderInfo const& info, RecordedParameters const& local,
			RecordedParameters const& inherited) const
		{
			if (!info.isValid()) return {};
			auto ref = ShaderReference::Parse(info.path.Get());
			auto const& library = ref.library;
			std::lock_guard lock(mutex_);
			if (auto it = selected_.find(library); it != selected_.end()) return it->second;
			if (associated_)
			{
				auto lookup = source_.lock();
				auto version = lookup ? lookup->Find(library) : nullptr;
				if (!version) throw std::invalid_argument("Missing shader library " + library);
				return version;
			}
			// A stale block alone cannot authorize recording new work with an
			// old program. Legacy graphs can still pin an explicit generation.
			for (auto* scope : { &local, &inherited })
				for (auto const& [key, block] : scope->FrozenParameters())
				{
					if (scope != &local && local.FrozenParameters().count(key)) continue;
					auto const& version = block->Version();
					if (version && version->name == library && version->Current() &&
						version->UsesBlock(ref.entry, key.Get())) return version;
				}
			return {};
		}
	public:
		GraphShaderVersions() = default;
		GraphShaderVersions(GraphShaderVersions const& rhs)
		{
			std::lock_guard lock(rhs.mutex_);
			if (rhs.pending_.data) throw std::logic_error("Cannot copy a graph during a shader upload");
			selected_ = rhs.selected_;
			source_ = rhs.source_;
			associated_ = rhs.associated_;
		}
		GraphShaderVersions& operator=(GraphShaderVersions const& rhs)
		{
			if (this == &rhs) return *this;
			std::scoped_lock lock(mutex_, rhs.mutex_);
			if (pending_.data || rhs.pending_.data) throw std::logic_error("Cannot assign a graph during a shader upload");
			selected_ = rhs.selected_;
			source_ = rhs.source_;
			associated_ = rhs.associated_;
			return *this;
		}

		void UseShaderLibrary(ShaderLibraryVersion const& version)
		{
			if (!version) throw std::invalid_argument("Missing shader library version");
			if (!version->WasPublished()) throw std::invalid_argument(version->name + " unpublished shader version");
			std::lock_guard lock(mutex_);
			if (associated_ && !version->BelongsTo(source_))
				throw std::invalid_argument(version->name + " foreign recording context");
			auto [it, added] = selected_.try_emplace(version->name, version);
			if (!added && it->second != version)
				throw std::invalid_argument(version->name + " conflicting shader library versions");
		}
		std::vector<ShaderLibraryVersion> RetainedShaderVersions() const
		{
			std::lock_guard lock(mutex_);
			std::vector<ShaderLibraryVersion> versions;
			versions.reserve(selected_.size());
			for (auto const& [name, version] : selected_) versions.push_back(version);
			return versions;
		}
		ShaderLibraryVersion ShaderVersion(ShaderInfo const& info, RecordedParameters const& call) const
		{
			if (call.RecordedProgram()) return call.RecordedProgram();
			auto ref = ShaderReference::Parse(info.path.Get());
			std::lock_guard lock(mutex_);
			auto it = selected_.find(ref.library);
			if (it == selected_.end()) throw std::invalid_argument(ref.library + " unresolved shader version");
			return it->second;
		}
		ShaderLibraryVersion ResolveShaderVersion(IShaderLibraryMounts const& owner, std::string const& name,
			RecordedParameters const& call) const
		{
			if (auto const& version = call.RecordedProgram())
			{
				if (version->name != name || !owner.OwnsShaderLibrary(version))
					throw std::invalid_argument(name + " foreign shader version");
				return version;
			}
			std::lock_guard lock(mutex_);
			auto it = selected_.find(name);
			if (it != selected_.end())
			{
				if (!owner.OwnsShaderLibrary(it->second)) throw std::invalid_argument(name + " foreign shader version");
				return it->second;
			}
			// Legacy graphs may defer program selection until first submission.
			// Initialization previews must never be captured by a graph.
			auto source = owner.RecordingContext().lock();
			auto version = source ? source->Find(name) : nullptr;
			if (!version) throw std::invalid_argument("Missing shader library " + name);
			selected_.emplace(name, version);
			return version;
		}
	};

	// 原生图进绑定面（csharp-native-direct-binding 2.2 / design D1）：链式构件在托管表面返回同一图对象。
	CA_BIND()
	class GPUGraph : public GraphShaderVersions
	{
	public:
		enum class EGraphStageType
		{
			eRenderPass,
			eComputePass,
			eTransferPass,
			eFinalPass
		};

		//Create a new render pass
		inline GPUGraph& AddPass(RenderPass const& renderPass);
		inline GPUGraph& Rast(RenderPass const& renderPass);
		inline GPUGraph& AddPass(ComputeBatch const& computePass);
		inline GPUGraph& Comp(ComputeBatch const& computePass);
		//Data Transition
		inline GPUGraph& ScheduleData(ImageHandle const& imageHandle, void const* data, uint64_t size, uint64_t offset = 0, CA_BIND_REQUIRE_COPY bool copy = true);
		inline GPUGraph& ScheduleData(BufferHandle const& bufferHandle, void const* data, uint64_t size, uint64_t offset = 0, CA_BIND_REQUIRE_COPY bool copy = true);
		// Non-empty reservations are exclusive until Finish on this same
		// thread. Keep the graph alive and do not retain the pointer past Finish.
		void* ReserveShaderUpload(castl::shared_ptr<GPUBuffer> const& buffer, uint64_t count, uint64_t first);
		void FinishShaderUpload(bool commit);
		uint64_t PendingUploadBytes() const;
		template<class T>
		GPUGraph& ScheduleData(ShaderBuffer<T> const& target, std::span<std::type_identity_t<T> const> records,
			uint64_t first = 0)
		{
			auto* data = static_cast<unsigned char*>(ReserveShaderUpload(target.Resource(), records.size(), first));
			if (!data) return *this;
			// Only the reserving thread may access this flag. Reject a nested
			// Finish from a writer before it can invalidate the active span.
			pending_.inWriter = true;
			try
			{
				target.Write(records, {data, records.size() * target.Stride()});
			}
			catch (...)
			{
				pending_.inWriter = false;
				FinishShaderUpload(false);
				throw;
			}
			pending_.inWriter = false;
			FinishShaderUpload(true);
			return *this;
		}
		template<detail::ByteUploadContainer TVector>
		GPUGraph& ScheduleData(ImageHandle const& imageHandle, TVector const& imageVector)
		{
			ScheduleData(imageHandle, imageVector.data(), imageVector.size() * sizeof(imageVector[0]));
			return *this;
		}
		template<detail::ByteUploadContainer TVector>
		GPUGraph& ScheduleData(BufferHandle const& bufferHandle, TVector const& bufferVector)
		{
			RequireByteUploadTarget(bufferHandle);
			ScheduleData(bufferHandle, bufferVector.data(), bufferVector.size() * sizeof(bufferVector[0]));
			return *this;
		}
		//Allocate a graph local image
		inline GPUGraph& AllocImage(ImageHandle const& imageHandle, GPUTextureDescriptor const& desc);
		//Allocate a graph local buffer
		inline GPUGraph& AllocBuffer(BufferHandle const& bufferHandle, GPUBufferDescriptor const& desc);
		inline GPUGraph& Present(ImageHandle const& windowHandle)
		{
			if (windowHandle.GetType() == ImageHandle::ImageType::Backbuffer)
			{
				m_FinalizePass.m_PresentBackBuffers.push_back(windowHandle);
			}
			return *this;
		}
		inline GPUGraph& Finalize(ImageHandle const& imageHandle, ETextureAccessType textureUsage);
		template<detail::ByteUploadContainer TVector>
		GPUGraph& AllocAndUploadBuffer(BufferHandle const& bufferHandle, TVector const& bufferVector)
		{
			RequireByteUploadTarget(bufferHandle);
			AllocBuffer(bufferHandle, GPUBufferDescriptor::Create(bufferVector.size(), sizeof(bufferVector[0])));
			ScheduleData(bufferHandle, bufferVector.data(), bufferVector.size() * sizeof(bufferVector[0]));
			return *this;
		}

		// Check the recorded attachment state, including changes made after New().
		// A load alone preserves an earlier write in this graph, never last frame's pixels.
		bool StoresExternalColor(ImageHandle const& target) const;
		bool HasPresentation() const { return !m_FinalizePass.m_PresentBackBuffers.empty(); }

		castl::vector<EGraphStageType> const& GetGraphStages() const { return m_StageTypes; }
		castl::deque<RenderPass> const& GetRenderPasses() const { return m_RenderPasses; }
		// csharp-render-shader-constants 任务 2.2：受控可变 pass 访问器。
		// 只给脚本适配层在**提交之前**把参数结构绑到既有 pass（`AddTrianglePass` 当场 `AddPass`，
		// 不延迟建图；这里就是事后补写参数的唯一通道）。调用方 MUST 先自己核对下标：
		// `index < GetRenderPasses().size()`。`m_RenderPasses` 是 `deque`，引用在下标不失效的前提下稳定。
		RenderPass& GetRenderPassForWrite(uint32_t index)
		{
			CA_ASSERT(index < m_RenderPasses.size(), "GetRenderPassForWrite 下标越界:{}", index);
			return m_RenderPasses[index];
		}
		castl::deque<ComputeBatch> const& GetComputePasses() const { return m_ComputePasses; }
		castl::vector<GPUDataTransfers> const& GetDataTransfers() const { return m_DataTransfers; }
		castl::vector<uint32_t> const& GetPassIndices() const { return m_PassIndices; }
		UploadDataHolder const& GetUploadDataHolder() const { return m_DataHolder; }
		GraphResourceManager<GPUTextureDescriptor> const& GetImageManager() const { return m_InternalImageManager; }
		GraphResourceManager<GPUBufferDescriptor> const& GetBufferManager() const { return m_InternalBufferManager; }
		FinalizePass const& GetFinalizePass() const { return m_FinalizePass; }
		//castl::vector<ImageHandle> const& GetPresentBackBuffers() const { return m_PresentBackBuffers; }
	private:
		friend struct detail::GraphRecordTransfer;
		void CheckShaderUpload(GPUBuffer const& buffer) const;
		static void RequireByteUploadTarget(BufferHandle const& handle)
		{
			// Scalar records have no ShaderRecord tag. Erasing their target
			// must not select the convenience overload based on sizeof.
			if (auto buffer = handle.GetExternalManagedBuffer(); buffer && buffer->ShaderStride())
				throw std::invalid_argument("Use a typed shader buffer or explicit bytes");
		}
		// Both native snapshots and decoded records publish the same three entries.
		// Append the pass last so a failed insertion cannot leave a partial stage.
		template<class Pass>
		void AppendRaster(Pass&& pass)
		{
			RenderPass record(std::forward<Pass>(pass));
			record.CaptureDirect(record.shaderStructs);
			for (auto& batch : record.m_DrawCallBatches)
			{
				batch.CaptureDirect(batch.shaderStructs);
				auto const& shader = batch.pipelineStateDesc.m_ShaderInfo;
				batch.program_ = CaptureProgram(shader.isValid() ? shader : record.GetPipelineStates().m_ShaderInfo,
					batch, record);
			}
			AppendStage(EGraphStageType::eRenderPass, m_RenderPasses, std::move(record));
		}

		template<class Records, class Pass>
		void AppendStage(EGraphStageType stage, Records& records, Pass&& pass)
		{
			auto const oldSize = m_PassIndices.size();
			m_StageTypes.push_back(stage);
			try
			{
				m_PassIndices.push_back(static_cast<uint32_t>(records.size()));
				records.push_back(std::forward<Pass>(pass));
			}
			catch (...)
			{
				if (m_PassIndices.size() != oldSize) m_PassIndices.pop_back();
				m_StageTypes.pop_back();
				throw;
			}
		}

		//Render Passes
		castl::deque<RenderPass> m_RenderPasses;
		//Compute Passes
		castl::deque<ComputeBatch> m_ComputePasses;
		//Data Syncs
		friend GPUGraph& CopyExternalTexture(GPUGraph&, ExternalTextureBorrow const&, ImageHandle const&,
		                                     castl::shared_ptr<TextureRegionReadback>);
		bool NeedsTransferStage() const
		{
			return m_StageTypes.empty() || m_StageTypes.back() != EGraphStageType::eTransferPass ||
			    !m_DataTransfers.back().m_ExternalTextureTransfers.empty();
		}
		GPUDataTransfers& CurrentTransfer()
		{
			if (NeedsTransferStage()) AppendStage(EGraphStageType::eTransferPass, m_DataTransfers, GPUDataTransfers{});
			return m_DataTransfers.back();
		}
		castl::vector<GPUDataTransfers> m_DataTransfers;
		//Stages
		castl::vector<EGraphStageType> m_StageTypes;
		//Stage To Pass Index
		castl::vector<uint32_t> m_PassIndices;
		//
		FinalizePass m_FinalizePass;
		//Submit Data Holder
		UploadDataHolder m_DataHolder;
		//Internal Resources
		GraphResourceManager<GPUTextureDescriptor> m_InternalImageManager;
		GraphResourceManager<GPUBufferDescriptor> m_InternalBufferManager;
		//castl::vector<ImageHandle> m_PresentBackBuffers;
	};
	// 模板形态与返回位置记录容器的排除（csharp-native-direct-binding 2.2）：每条带理由。
	// `ScheduleData` 的模板便利形态**不写 SKIP**：按名字写的跳过会把同名的两条内存窗重载
	// （D2 的字节上传通道）一起排掉；模板形态由生成器的"同名已有可绑非模板实现 ⇒ 自动排除"处理。
	CA_BIND_SKIP(AllocAndUploadBuffer, "① 模板方法：便利方法（AllocBuffer + ScheduleData 组合），本批不绑")
	CA_BIND_SKIP(GetRenderPasses, "本轮未实现：返回位置的记录容器（D11 只定义记录输入方向）")
	CA_BIND_SKIP(GetRenderPassForWrite, "本轮未实现：出参方向记录（本批只定义记录输入方向）")
	CA_BIND_SKIP(GetComputePasses, "本轮未实现：返回位置的记录容器（D11 只定义记录输入方向）")
	CA_BIND_SKIP(GetDataTransfers, "本轮未实现：元素记录 GPUDataTransfers 的形状未在本批序列化批登记")
	CA_BIND_SKIP(GetUploadDataHolder, "本轮未实现：记录含 void const* 成员（不可序列化）")
	CA_BIND_SKIP(GetImageManager, "本轮未实现：模板化内部资源管理器记录，无绑定形状")
	CA_BIND_SKIP(GetBufferManager, "本轮未实现：模板化内部资源管理器记录，无绑定形状")
	CA_BIND_SKIP(GetFinalizePass, "本轮未实现：记录含键非 NameHash 的映射（D11 的 MUST NOT）")
	// `GetGraphStages` 的元素是枚举、`GetPassIndices` 是标量：后者从 1.6 起按 D13 的标量容器
	// 两段式进表（Count + Copy），前者仍排除 —— 它的消费点（3.1 对账）没有"数 pass"的需求，
	// 而 D13 只给标量容器开了通道，枚举容器要另立形状批（点名留档，不静默降级）。
	CA_BIND_SKIP(GetGraphStages, "本轮未实现：返回位置的**枚举**容器（D13 只开标量容器两段式；枚举容器另立形状批）")

	// A native borrow cannot be marshalled or replayed. Keep this operation in
	// its own transfer stage so surrounding uploads retain their exact ordering.
	inline bool HasBorrowedTextures(GPUGraph const& graph)
	{
		for (auto const& pass : graph.GetDataTransfers())
			if (!pass.m_ExternalTextureTransfers.empty()) return true;
		return false;
	}
	inline bool ClaimBorrowedTextures(GPUGraph const& graph)
	{
		for (auto const& pass : graph.GetDataTransfers())
			for (auto const& transfer : pass.m_ExternalTextureTransfers)
				if (!transfer.Claim()) return false;
		return true;
	}

	inline GPUGraph& CopyExternalTexture(GPUGraph& graph, ExternalTextureBorrow const& source,
	                                     ImageHandle const& target,
	                                     castl::shared_ptr<TextureRegionReadback> readback = {})
	{
		GPUDataTransfers pass;
		pass.m_ExternalTextureTransfers.emplace_back(source, target, std::move(readback));
		auto const oldSize = graph.m_PassIndices.size();
		graph.m_StageTypes.push_back(GPUGraph::EGraphStageType::eTransferPass);
		try
		{
			graph.m_PassIndices.push_back(static_cast<uint32_t>(graph.m_DataTransfers.size()));
			graph.m_DataTransfers.push_back(std::move(pass));
		}
		catch (...)
		{
			if (graph.m_PassIndices.size() != oldSize) graph.m_PassIndices.pop_back();
			graph.m_StageTypes.pop_back();
			throw;
		}
		return graph;
	}

	inline bool GPUGraph::StoresExternalColor(ImageHandle const& target) const
	{
		auto texture = target.GetExternalManagedTexture();
		if (!texture) return false;
		bool stored = false;
		for (auto const& pass : m_RenderPasses)
		{
			for (uint32_t i = 0; i < pass.GetColorAttachmentCount(); ++i)
			{
				if (pass.GetAttachments()[i].GetExternalManagedTexture() != texture) continue;
				auto const& config = pass.GetAttachmentConfig(i);
				bool written = config.loadOp == EAttachmentLoadOp::eClear ||
					(config.loadOp == EAttachmentLoadOp::eLoad && stored);
				for (auto const& batch : pass.GetDrawCallBatches())
					for (auto const& draw : batch.m_DrawCalls)
					{
						auto const& info = draw.GetDrawInfo();
						if (info.instanceCount && (info.drawIndexed ? info.indexCount : info.vertexCount))
							written = true;
					}
				stored = written && config.storeOp == EAttachmentStoreOp::eStore;
			}
		}
		return stored;
	}

	template<typename TSS, typename TSSRange>
	static void ForeachShaderStructs(TSSRange const& inShaderStructRange, castl::function<void(TSS const&)> callback)
	{
		castl::deque<castl::shared_ptr<ShaderStruct>> shaderStructs;
		for (castl::shared_ptr<ShaderStruct> const& shaderStruct : inShaderStructRange)
		{
			CA_ASSERT_BREAK(shaderStruct != nullptr, "Shader Struct Is Null, Why!?");
			shaderStructs.push_back(shaderStruct);
		}
		/*auto& drawcallBatchs = renderPass.GetDrawCallBatches();
		for (auto& batch : drawcallBatchs)
		{
			for (auto shaderStruct : batch.shaderStructs)
			{
				CA_ASSERT_BREAK(shaderStruct.second != nullptr, "Shader Struct Is Null, Why!?");
				shaderStructs.push_back(shaderStruct.second);
			}
		}*/
		while (!shaderStructs.empty())
		{
			auto shaderStruct = shaderStructs.front();
			TSS* pStruct = static_cast<TSS*>(shaderStruct.get());
			CA_ASSERT_BREAK(pStruct != nullptr, "Shader Struct Is Null, Why!?");
			callback(*pStruct);
			shaderStructs.pop_front();
			for (auto& subArgPairs : pStruct->GetSubStructs())
			{
				for (auto subStruct : subArgPairs.second)
				{
					shaderStructs.push_back(subStruct);
				}
			}
		}
	}

	RenderPass& RenderPass::SetPipelineState(const CPipelineStateObject& pipelineState)
	{
		m_PipelineStates.m_PipelineStates = pipelineState;
		return *this;
	}
	RenderPass& RenderPass::SetInputAssemblyStates(InputAssemblyStates assemblyStates)
	{
		m_PipelineStates.m_InputAssemblyStates = assemblyStates;
		return *this;
	}

	//RenderPass& RenderPass::PushShaderArguments(castl::string const& name, castl::shared_ptr<ShaderArgList> const& shaderArguments)
	//{
	//	//m_PipelineStates.shaderArgLists.push_back(castl::make_pair(name, shaderArguments));
	//	return *this;
	//}

	inline RenderPass& RenderPass::SetParam(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& shaderStruct)
	{
		CaptureParameter(shaderStructs, name, shaderStruct);
		return *this;
	}

	//RenderPass& RenderPass::SetShaders(IShaderSet const* shaderSet)
	//{
	//	m_PipelineStates.m_ShaderSet = shaderSet;
	//	return *this;
	//}

	RenderPass& RenderPass::SetShaderInfo(ShaderInfo const& shaderInfo)
	{
		m_PipelineStates.m_ShaderInfo = shaderInfo;
		return *this;
	}

	RenderPass& RenderPass::DrawCall(DrawCallBatch const& drawcall)
	{
		Batch(drawcall);
		return *this;
	}

	RenderPass& RenderPass::Batch(DrawCallBatch const& drawcall)
	{
		auto record = drawcall;
		record.CaptureDirect(record.shaderStructs);
		m_DrawCallBatches.push_back(std::move(record));
		return *this;
	}

	// Only generated decoders own their local records through their last use.
	// Public builders keep their const& snapshot semantics, including temporaries.
	struct detail::GraphRecordTransfer
	{
		static void Append(DrawCallBatch& batch, DrawCall&& draw)
		{
			batch.m_DrawCalls.push_back(std::move(draw));
		}
		static void Append(RenderPass& pass, DrawCallBatch&& batch)
		{
			batch.CaptureDirect(batch.shaderStructs);
			pass.m_DrawCallBatches.push_back(std::move(batch));
		}
		static GPUGraph& Append(GPUGraph& graph, RenderPass&& pass)
		{
			graph.AppendRaster(std::move(pass));
			return graph;
		}
	};

	GPUGraph& GPUGraph::AddPass(RenderPass const& renderPass)
	{
		AppendRaster(renderPass);
		return *this;
	}

	GPUGraph& GPUGraph::Rast(RenderPass const& renderPass)
	{
		AppendRaster(renderPass);
		return *this;
	}

	GPUGraph& GPUGraph::AddPass(ComputeBatch const& computePass)
	{
		auto record = computePass;
		record.CaptureDirect(record.shaderStructs);
		for (auto& dispatch : record.dispatchs)
		{
			dispatch.CaptureDirect(dispatch.shaderStructs);
			dispatch.program_ = CaptureProgram(dispatch.m_ShaderInfo, dispatch, record);
		}
		AppendStage(EGraphStageType::eComputePass, m_ComputePasses, std::move(record));
		return *this;
	}

	GPUGraph& GPUGraph::Comp(ComputeBatch const& computePass)
	{
		AddPass(computePass);
		return *this;
	}

	GPUGraph& GPUGraph::ScheduleData(ImageHandle const& imageHandle, void const* data, uint64_t size, uint64_t offset, bool copy)
	{
		auto& transfer = CurrentTransfer();
		if (copy)
		{
			uint64_t dataIndex = m_DataHolder.AddData(data, size);
			transfer.m_ImageDataUploads.push_back(castl::make_pair(imageHandle
				, GPUDataTransfers::DataReference::Create(nullptr, dataIndex, offset, size, true)));
		}
		else
		{
			transfer.m_ImageDataUploads.push_back(castl::make_pair(imageHandle
				, GPUDataTransfers::DataReference::Create(data, 0, offset, size, false)));
		}

		return *this;
	}
	GPUGraph& GPUGraph::ScheduleData(BufferHandle const& bufferHandle, void const* data, uint64_t size, uint64_t offset, bool copy)
	{
		auto& transfer = CurrentTransfer();
		if (copy)
		{
			uint64_t dataIndex = m_DataHolder.AddData(data, size);
			transfer.m_BufferDataUploads.push_back(castl::make_pair(bufferHandle
				, GPUDataTransfers::DataReference::Create(nullptr, dataIndex, offset, size, true)));
		}
		else
		{
			transfer.m_BufferDataUploads.push_back(castl::make_pair(bufferHandle
				, GPUDataTransfers::DataReference::Create(data, 0, offset, size, false)));
		}

		return *this;
	}
	GPUGraph& GPUGraph::AllocImage(ImageHandle const& imageHandle, GPUTextureDescriptor const& desc)
	{
		if (imageHandle.GetType() != ImageHandle::ImageType::Internal)
			return *this;
		m_InternalImageManager.RegisterHandle(imageHandle.GetKey(), desc);
		return *this;
	}
	GPUGraph& GPUGraph::AllocBuffer(BufferHandle const& bufferHandle, GPUBufferDescriptor const& desc)
	{
		if (bufferHandle.GetType() != BufferHandle::BufferType::Internal)
			return *this;
		m_InternalBufferManager.RegisterHandle(bufferHandle.GetKey(), desc);
		return *this;
	}

	GPUGraph& GPUGraph::Finalize(ImageHandle const& imageHandle, ETextureAccessType textureUsage)
	{
		m_FinalizePass.m_ImageUsages[imageHandle] = textureUsage;
		return *this;
	}

}

// `ViewRectData` 的生成物（归属目录 `Interface/RenderInterface`，产物在构建目录的 `codegen/Interface_RenderInterface/`）。
// 消费方自己记一遍 —— `HashObj<T>` / `cacore::hash<T>` 在**实例化**时就要看到这些特化，看不到时
// "平凡可拷贝"的宿主会退化成整块按字节（同一类型的两个不同实例在链接期合并，口径由链接器定）。
#include "ViewRectData.codegen.h"
