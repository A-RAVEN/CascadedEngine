#include "../../../Tools/GpuSyncTrace.h"
#include "GPUResourceStates.h"
#include "../../../Tools/TransientIntervalTrace.h"
#include <GPUGraph/GPUResourceBindingInstance.h>
#include <codecvt>
#include <RenderBackend_D3D12.h>
#include <Utils/InterfaceTranslation.h>
#include <ResourceManagment/D3DImageObject.h>
#include <ResourceManagment/D3DBufferObject.h>
#include <algorithm>
#include <map>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#ifdef CA_SHADER_LIFETIME_PROBES
#include <cstring>
#include "../../../Tools/GpuSyncPlacement.h"
#endif

namespace graphics_backend
{
	DescriptorAllocation const& TextureResourceViews::GetResourceView(EResourceViewType viewType
		, GPUTextureView const& textureView) const
	{
		auto views = resourceViews.find(textureView);
		if (views == resourceViews.end()) throw std::invalid_argument("Texture view not found");
		switch (viewType)
		{
		case EResourceViewType::eSRV:
			return views->second.srv;
		case EResourceViewType::eUAV:
			return views->second.uav;
		case EResourceViewType::eRTV:
			return views->second.rtv;
		case EResourceViewType::eDSV:
			return views->second.dsv;
		default:
			throw std::invalid_argument("Incompatible texture view " + std::to_string(int(viewType)));
		}
	}
	DescriptorAllocation const& TextureResourceViews::EnsureSRV_NoLock(RenderBackend_D3D12* app, CPUDescriptorAllocatorSet& allocatorSet, ID3D12Resource* pResource, GPUTextureDescriptor const& desc, GPUTextureView const& textureView)
	{
		auto& views = resourceViews[textureView];
		if (views.srv.IsValid())
			return views.srv;
		auto srvDesc = GetSRVDescFromGPUTextureDescriptor(desc, textureView);
		auto& allocator = allocatorSet.m_SRV_UAV_CBV_Allocator;
		views.srv = allocator.AllocDescriptors(1);
		app->GetDevice()->CreateShaderResourceView(pResource
			, &srvDesc
			, views.srv.CPUHandle());
#ifdef CA_SHADER_LIFETIME_PROBES
		if (srvDesc.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE3D)
			GS_EVENT("volume_srv res=%llu view=%llu depth=%u mip=%u mips=%u format=%u",
				gs_trace::id(pResource), gs_trace::id(views.srv.CPUHandle().ptr),
				unsigned(pResource->GetDesc().DepthOrArraySize), srvDesc.Texture3D.MostDetailedMip,
				srvDesc.Texture3D.MipLevels, unsigned(srvDesc.Format));
		if (srvDesc.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D)
			IV_EVENT("srv_2d view=%llu res=%llu mip=%u mips=%u plane=%u format=%u",
				gs_trace::id(views.srv.CPUHandle().ptr), gs_trace::id(pResource), srvDesc.Texture2D.MostDetailedMip,
				srvDesc.Texture2D.MipLevels, srvDesc.Texture2D.PlaneSlice, unsigned(srvDesc.Format));
#endif
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::tracing)
			printf("[alloc-view] type=srv resource=%p format=%u\n", static_cast<void*>(pResource), UINT(srvDesc.Format));
#endif
		return views.srv;
	}

	DescriptorAllocation const& TextureResourceViews::EnsureUAV_NoLock(RenderBackend_D3D12* app, CPUDescriptorAllocatorSet& allocatorSet, ID3D12Resource* pResource, GPUTextureDescriptor const& desc, GPUTextureView const& textureView)
	{
		auto& views = resourceViews[textureView];
		if (views.uav.IsValid())
			return views.uav;
		auto uavDesc = GetUAVDescFromGPUTextureDescriptor(desc, textureView);
		auto& allocator = allocatorSet.m_SRV_UAV_CBV_Allocator;
		views.uav = allocator.AllocDescriptors(1);
		app->GetDevice()->CreateUnorderedAccessView(pResource
			, nullptr
			, &uavDesc
			, views.uav.CPUHandle());
#ifdef CA_SHADER_LIFETIME_PROBES
		if (uavDesc.ViewDimension == D3D12_UAV_DIMENSION_TEXTURE3D)
			GS_EVENT("volume_uav res=%llu view=%llu depth=%u mip=%u first=%u slices=%u format=%u",
				gs_trace::id(pResource), gs_trace::id(views.uav.CPUHandle().ptr),
				unsigned(pResource->GetDesc().DepthOrArraySize), uavDesc.Texture3D.MipSlice,
				uavDesc.Texture3D.FirstWSlice, uavDesc.Texture3D.WSize, unsigned(uavDesc.Format));
		if (allocation_probe::tracing)
			printf("[alloc-view] type=uav resource=%p format=%u\n", static_cast<void*>(pResource), UINT(uavDesc.Format));
#endif
		return views.uav;
	}

	DescriptorAllocation const& TextureResourceViews::EnsureRTV_NoLock(RenderBackend_D3D12* app, CPUDescriptorAllocatorSet& allocatorSet, ID3D12Resource* pResource, GPUTextureDescriptor const& desc, GPUTextureView const& textureView)
	{
		auto& views = resourceViews[textureView];
		if (views.rtv.IsValid())
			return views.rtv;
		auto& allocator = allocatorSet.m_RTV_Allocator;
		views.rtv = allocator.AllocDescriptors(1);

		auto rtvDesc = GetRTVDescFromTextureDescriptor(desc);
		app->GetDevice()->CreateRenderTargetView(pResource
			, &rtvDesc
			, views.rtv.CPUHandle());
#ifdef CA_SHADER_LIFETIME_PROBES
		if (rtvDesc.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2D)
			IV_EVENT("rtv_2d view=%llu res=%llu mip=%u plane=%u format=%u",
				gs_trace::id(views.rtv.CPUHandle().ptr), gs_trace::id(pResource), rtvDesc.Texture2D.MipSlice,
				rtvDesc.Texture2D.PlaneSlice, unsigned(rtvDesc.Format));
#endif
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::tracing)
			printf("[alloc-view] type=rtv resource=%p format=%u\n", static_cast<void*>(pResource), UINT(rtvDesc.Format));
#endif
		return views.rtv;
	}

	DescriptorAllocation const& TextureResourceViews::EnsureDSV_NoLock(RenderBackend_D3D12* app, CPUDescriptorAllocatorSet& allocatorSet, ID3D12Resource* pResource, GPUTextureDescriptor const& desc, GPUTextureView const& textureView)
	{
		auto& views = resourceViews[textureView];
		if (views.dsv.IsValid())
			return views.dsv;
		auto& allocator = allocatorSet.m_DSV_Allocator;
		views.dsv = allocator.AllocDescriptors(1);

		auto dsvDesc = GetDSVDescFromTextureDescriptor(desc);
		app->GetDevice()->CreateDepthStencilView(pResource
			, &dsvDesc
			, views.dsv.CPUHandle());
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::tracing)
			printf("[alloc-view] type=dsv resource=%p format=%u\n", static_cast<void*>(pResource), UINT(dsvDesc.Format));
#endif
		return views.dsv;
	}

	DescriptorAllocation const& TextureResourceViews::EnsureSRV(RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet
		, castl::shared_mutex& inMutex
		, ID3D12Resource* pResource
		, GPUTextureDescriptor const& desc
		, GPUTextureView const& textureView)
	{
		{
			castl::shared_lock lock(inMutex);
			auto& views = resourceViews[textureView];
			if (views.srv.IsValid())
				return views.srv;
		}
		{
			castl::unique_lock lock(inMutex);
			return EnsureSRV_NoLock(app, allocatorSet, pResource, desc, textureView);
		}
	}

	DescriptorAllocation const& TextureResourceViews::EnsureUAV(RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet
		, castl::shared_mutex& inMutex
		, ID3D12Resource* pResource
		, GPUTextureDescriptor const& desc
		, GPUTextureView const& textureView)
	{
		{
			castl::shared_lock lock(inMutex);
			auto& views = resourceViews[textureView];
			if (views.uav.IsValid())
				return views.uav;
		}
		{
			castl::unique_lock lock(inMutex);
			return EnsureUAV_NoLock(app, allocatorSet, pResource, desc, textureView);
		}
	}

	DescriptorAllocation const& TextureResourceViews::EnsureRTV(RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet
		, castl::shared_mutex& inMutex
		, ID3D12Resource* pResource
		, GPUTextureDescriptor const& desc
		, GPUTextureView const& textureView)
	{
		{
			castl::shared_lock lock(inMutex);
			auto& views = resourceViews[textureView];
			if (views.rtv.IsValid())
				return views.rtv;
		}
		{
			castl::unique_lock lock(inMutex);
			return EnsureRTV_NoLock(app, allocatorSet, pResource, desc, textureView);
		}
	}

	DescriptorAllocation const& TextureResourceViews::EnsureDSV(RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet
		, castl::shared_mutex& inMutex
		, ID3D12Resource* pResource
		, GPUTextureDescriptor const& desc
		, GPUTextureView const& textureView)
	{
		{
			castl::shared_lock lock(inMutex);
			auto& views = resourceViews[textureView];
			if (views.dsv.IsValid())
				return views.dsv;
		}
		{
			castl::unique_lock lock(inMutex);
			return EnsureDSV_NoLock(app, allocatorSet, pResource, desc, textureView);
			
		}
	}

	D3D12GraphLocalResourceManager::D3D12GraphLocalResourceManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app)
		, p_AliasedAllocator(nullptr)
	{
	}

	void D3D12GraphLocalResourceManager::SetAllocator(AliasedMemoryAllocator* allocator)
	{
		p_AliasedAllocator = allocator;
	}

	void D3D12GraphLocalResourceManager::AddTexture(ImageHandle const& imageHandle
		, GPUTextureDescriptor const& resourceDesc)
	{
		auto& resouceData = imageHandleToResource[imageHandle];
		resouceData.resourceDesc = resourceDesc;
	}

	//void D3D12GraphLocalResourceManager::AddTexture(ImageHandle const& imageHandle
	//	, GPUTextureDescriptor const& resourceDesc
	//	, GPUTextureView const& textureView)
	//{
	//	auto& resouceData = imageHandleToResource[imageHandle];
	//	resouceData.resourceDesc = resourceDesc;
	//}
	void D3D12GraphLocalResourceManager::AddBuffer(BufferHandle const& bufferHandle, GPUBufferDescriptor const& resourceDesc)
	{
		bufferHandleToResource[bufferHandle].resourceDesc = resourceDesc;
	}

#include "GraphBufferPages.inc"

	void D3D12GraphLocalResourceManager::AllocateAliasedResources(uint32_t resourceBatchCount
		, castl::unordered_map<ImageHandle, ResourceUsageRangeData> const& imageLifeTimes
		, castl::unordered_map<BufferHandle, ResourceUsageRangeData> const& bufferLifeTimes
		, GPUConstantBufferManager const& constantBufferManager, bool reuse
	)
	{
		CA_ASSERT_BREAK(p_AliasedAllocator != nullptr, "Null Aliased Allocator");
		struct ResourceAllocationPasses
		{
			std::vector<std::pair<ImageHandle, uint32_t>> newImagesOnThisPass;
			std::vector<ImageHandle> releasedImagesAfterThisPass;
			std::vector<std::pair<BufferHandle, uint32_t>> newBuffersOnThisPass;
			std::vector<BufferHandle> releasedBuffersAfterThisPass;
		};

		castl::vector<ResourceAllocationPasses> allocationPasses(resourceBatchCount);

		for (auto& imgPair : imageLifeTimes)
		{
			auto& img = imgPair.first;
			auto& resource = imageHandleToResource[img];
			resource.usages = imgPair.second.allUsages;
			if (img.IsIntternal())
			{
				auto& lifeTime = imgPair.second.lifeTime;
				allocationPasses[lifeTime.head()].newImagesOnThisPass.emplace_back(img, lifeTime.end());
				allocationPasses[lifeTime.end()].releasedImagesAfterThisPass.push_back(img);
			}
		}

		for (auto& bufPair : bufferLifeTimes)
		{
			auto& buf = bufPair.first;
			auto& resource = bufferHandleToResource[buf];
			resource.usages = bufPair.second.allUsages;
			if (buf.IsIntternal())
			{
				auto& lifeTime = bufPair.second.lifeTime;
				allocationPasses[lifeTime.head()].newBuffersOnThisPass.emplace_back(buf, lifeTime.end());
				allocationPasses[lifeTime.end()].releasedBuffersAfterThisPass.push_back(buf);
			}
		}

		for (auto const& page : constantBufferManager.Pages())
		{
			if (page.last >= resourceBatchCount || page.first > page.last)
				throw std::invalid_argument("Invalid D3D12 constant page lifetime");
			auto& resource = bufferHandleToResource[page.handle];
			resource.resourceDesc = GPUBufferDescriptor::Create(1, page.bytes);
			resource.usages = EResourceUsage::eConstantBuffer | EResourceUsage::eCopy;
			allocationPasses[page.first].newBuffersOnThisPass.emplace_back(page.handle, page.last);
			allocationPasses[page.last].releasedBuffersAfterThisPass.push_back(page.handle);
		}

		for (auto& allocationPass : allocationPasses)
		{
			auto const first = static_cast<uint32_t>(&allocationPass - allocationPasses.data());
			for (auto& [image, last] : allocationPass.newImagesOnThisPass)
			{
				auto& resource = imageHandleToResource[image];
				resource.gpuResource = p_AliasedAllocator->AllocateGPUResource(
					GetResourceDescFromTextureDescriptor(resource.resourceDesc, resource.usages, image.GetKey().GetHash())
					, D3D12_HEAP_TYPE::D3D12_HEAP_TYPE_DEFAULT
					, D3D12_RESOURCE_STATE_COMMON
					, { 0, first, uint32_t(resource.usages), image.GetKey().GetHash(), last });
			}

			for (auto& [buffer, last] : allocationPass.newBuffersOnThisPass)
			{
				auto& resource = bufferHandleToResource[buffer];
				auto& memory = GetApp()->GetMemoryDiagnostics();
				if (memory.Enabled() && !gpu_memory::Product(resource.resourceDesc.count, resource.resourceDesc.stride))
					memory.Fail();
				resource.gpuResource = p_AliasedAllocator->AllocateGPUResource(
					resource.storage == GraphBufferStorage::PhysicalPage
						? CD3DX12_RESOURCE_DESC::Buffer(CheckedBufferBytes(resource.resourceDesc))
						: GetResourceDescFromGPUBufferDescriptor(resource.resourceDesc, resource.usages, buffer.GetKey().GetHash())
					, D3D12_HEAP_TYPE::D3D12_HEAP_TYPE_DEFAULT
					, D3D12_RESOURCE_STATE_COMMON
					, { 0, first, uint32_t(resource.usages), buffer.GetKey().GetHash(), last });
			}

			if (!reuse) continue;
			for (auto& image : allocationPass.releasedImagesAfterThisPass)
			{
				auto& resource = imageHandleToResource[image];
				if (!AliasPinned(resource.gpuResource.GetResourceInfo().request.identity))
					resource.gpuResource.FreeVirtualMemmories();
			}

			for (auto& buffer : allocationPass.releasedBuffersAfterThisPass)
			{
				auto& resource = bufferHandleToResource[buffer];
				if (!AliasPinned(resource.gpuResource.GetResourceInfo().request.identity))
					resource.gpuResource.FreeVirtualMemmories();
			}
		}
#ifdef CA_SHADER_LIFETIME_PROBES
		if (reuse && gs_layout::enabled())
		{
			std::vector<AliasedMemoryAllocator::PlacementCandidate> candidates;
			for (auto const& [buffer, life] : bufferLifeTimes)
			{
				if (!buffer.IsIntternal()) continue;
				auto const& allocation = bufferHandleToResource.at(buffer).gpuResource;
				if (allocation.GetResourceInfo().m_Size < 2 * D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) continue;
				if (life.states.size() != 2 || !life.states.front().batchID)
					throw std::runtime_error("Controlled buffer requires two shader accesses");
				auto const& write = life.states.front();
				auto const& read = life.states.back();
				if (write.state.resourceUsage != EResourceUsage::eShaderUnorderedAccess || !write.state.Write() ||
					read.state.resourceUsage != EResourceUsage::eShaderResource || !read.state.ReadOnly() ||
					write.state.NotUsed() || read.state.NotUsed() || read.batchID != write.batchID + 1 ||
					write.state.queueTypes != read.state.queueTypes ||
					(write.state.queueTypes != EGPUQueueType::eDirect && write.state.queueTypes != EGPUQueueType::eCompute))
					throw std::runtime_error("Invalid controlled buffer lifetime");
				// The controlled fan-in has one buffer per queue at equal depth.
				// Make the stable depth sort independent of handle-map iteration.
				AliasedMemoryAllocator::PlacementCandidate candidate{ &allocation, 0, write.batchID, read.batchID };
				if (write.state.queueTypes == EGPUQueueType::eDirect)
					candidates.insert(candidates.begin(), candidate);
				else candidates.push_back(candidate);
			}
			if (!candidates.empty())
			{
				std::stable_sort(candidates.begin(), candidates.end(), [](auto const& a, auto const& b) {
					return a.firstBatch < b.firstBatch;
				});
				gs_layout::Plan plan;
				for (auto& candidate : candidates)
				{
					auto const& info = candidate.resource->GetResourceInfo();
					// Batch zero is reserved for pre-pass work on this backend.
					candidate.offset = plan.place(info.m_Size, info.m_Alignment, candidate.firstBatch - 1, candidate.lastBatch - 1);
				}
				p_AliasedAllocator->ReservePlacementRegion(candidates, plan.finish());
			}
		}
#endif
	}

	GraphPlacement const& D3D12GraphLocalResourceManager::Placement(ImageHandle const& image) const
	{
		return GetImageResource(image)->gpuResource.GetResourceInfo().placement;
	}

	GraphPlacement const& D3D12GraphLocalResourceManager::Placement(BufferHandle const& buffer) const
	{
		return GetBufferResource(buffer)->gpuResource.GetResourceInfo().placement;
	}

	void D3D12GraphLocalResourceManager::DiscardUnboundPlacements()
	{
		auto discard = [](auto& resources) {
			for (auto& [handle, info] : resources)
			{
				if (!handle.IsIntternal()) continue;
				info.pResource = nullptr;
				info.gpuResource = {};
			}
		};
		discard(imageHandleToResource);
		discard(bufferHandleToResource);
		p_AliasedAllocator->Reset();
	}

	void D3D12GraphLocalResourceManager::CommitAliasedResources()
	{
		CA_ASSERT_BREAK(p_AliasedAllocator != nullptr, "Null Aliased Allocator");
		p_AliasedAllocator->CommitAllocations();
		for (auto& pair : imageHandleToResource)
		{
			castl::wstring_convert<castl::codecvt_utf8<wchar_t>> converter;
			auto&& [imageHandle, resourceData] = pair;
			switch (imageHandle.GetType())
			{
			case ImageHandle::ImageType::Internal:
			{
				if (resourceData.gpuResource.IsValid())
				{
					resourceData.pResource = resourceData.gpuResource.GetResource();
					resourceData.pResource->SetName(converter.from_bytes(pair.first.GetName().data()).c_str());
				}
				break;
			}
			case ImageHandle::ImageType::External:
			{
				resourceData.pResource = imageHandle.GetTexturePtr<D3DImageObject>()->GetGPUResource().GetResource();
				break;
			}
			case ImageHandle::ImageType::Backbuffer:
			{
				resourceData.pResource = imageHandle.GetWindowPtr<WindowContext>()->GetCurrentBackBufferResource().Get();
				break;
			}
			}

		}
		for (auto& pair : bufferHandleToResource)
		{
			castl::wstring_convert<castl::codecvt_utf8<wchar_t>> converter;
			auto&& [bufferHandle, resourceData] = pair;
			switch (bufferHandle.GetType())
			{
			case BufferHandle::BufferType::Internal:
			{
				if (resourceData.storage == GraphBufferStorage::Slice)
				{
					// Only the physical page participated in placement and virtual
					// release. The alias handle is a non-owning slot/cycle reference.
					auto const* page = GetBufferResource(resourceData.owner);
					if (!page || page->storage != GraphBufferStorage::PhysicalPage || !page->gpuResource.IsValid())
						throw std::invalid_argument("Missing D3D12 graph buffer page");
					resourceData.gpuResource = page->gpuResource;
					resourceData.pResource = resourceData.gpuResource.GetResource();
#ifdef CA_SHADER_LIFETIME_PROBES
					InjectGraphBufferOverlap(resourceData.range);
#endif
				}
				else if (resourceData.gpuResource.IsValid())
				{
					resourceData.pResource = resourceData.gpuResource.GetResource();
					resourceData.pResource->SetName(converter.from_bytes(pair.first.GetName().data()).c_str());
				}
				break;
			}
			case BufferHandle::BufferType::External:
			{
				resourceData.pResource = bufferHandle.GetBufferPtr<D3DBufferObject>()->GetGPUResource().GetResource();
				break;
			}
			}

		}
	}

	void D3D12GraphLocalResourceManager::Reset()
	{
		p_AliasedAllocator = nullptr;
		imageHandleToResource.clear();
		bufferHandleToResource.clear();
		pinnedAliases.clear();
		logicalBufferCount = 0;
	}

	DescriptorAllocation D3D12GraphLocalResourceManager::EnsureResourceView(ImageHandle const& imageHandle, EResourceViewType viewType, CPUDescriptorAllocatorSet& allocatorSet, GPUTextureView const& textureView)
	{
		switch (imageHandle.GetType())
		{
		case ImageHandle::ImageType::Internal:
		{
			TextureResourceAllocationInfo* imageResource = GetImageResource(imageHandle);
			if (!imageResource) throw std::invalid_argument("Unknown internal image " + std::string(imageHandle.GetName()));
			return imageResource->EnsureResourceView(viewType, GetApp(), allocatorSet, textureView);
		}
		case ImageHandle::ImageType::External:
		{
			auto* imageObject = imageHandle.GetTexturePtr<D3DImageObject>();
			if (imageObject == nullptr)
			{
				throw std::invalid_argument("Invalid Image handle " + std::string(imageHandle.GetName()));
			}
			return imageObject->EnsureResourceView(viewType, textureView);
		}
		case ImageHandle::ImageType::Backbuffer:
		{
			if (viewType != EResourceViewType::eRTV) throw std::invalid_argument("Backbuffer requires an RTV");
			auto* windowContext = imageHandle.GetWindowPtr<WindowContext>();
			if (windowContext == nullptr)
			{
				throw std::invalid_argument("Invalid Backbuffer handle " + std::string(imageHandle.GetName()));
			}
			return windowContext->EnsureCurrentBackBufferRTV();
		}
		default:
			throw std::invalid_argument("Invalid Image handle type");
		}
	}

	void D3D12GraphLocalResourceManager::CopyBufferView(BufferHandle const& bufferHandle, EResourceViewType viewType,
		CPUDescriptorAllocatorSet& allocatorSet, D3D12_CPU_DESCRIPTOR_HANDLE destination)
	{
		switch (bufferHandle.GetType())
		{
		case BufferHandle::BufferType::Internal:
		{
			BufferResourceAllocationInfo* bufferResource = GetBufferResource(bufferHandle);
			if (bufferResource == nullptr)
			{
				throw std::invalid_argument("Invalid Buffer handle " + std::string(bufferHandle.GetName()));
			}
			auto view = bufferResource->EnsureResourceView(viewType, GetApp(), allocatorSet);
			GetDevice()->CopyDescriptorsSimple(1, destination, view.CPUHandle(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			GS_EVENT("gbview obj=%llu res=%llu srv=%u source=%llu dest=%llu",
				gs_trace::id(bufferHandle.GetKey().GetHash()), gs_trace::id(bufferResource->pResource),
				unsigned(viewType == EResourceViewType::eSRV), gs_trace::id(view.CPUHandle().ptr), gs_trace::id(destination.ptr));
			return;
		}
		case BufferHandle::BufferType::External:
		{
			auto owner = bufferHandle.GetExternalManagedBuffer();
			auto* bufferObject = static_cast<D3DBufferObject*>(owner.get());
			if (bufferObject == nullptr)
			{
				throw std::invalid_argument("Invalid Buffer handle " + std::string(bufferHandle.GetName()));
			}
			bufferObject->CopyResourceView(viewType, destination);
			return;
		}
		default:
			throw std::invalid_argument("Invalid Buffer handle type");
		}
	}

	ID3D12Resource* D3D12GraphLocalResourceManager::GetImageD3D12Resource(ImageHandle const& imageHandle) const
	{
		switch (imageHandle.GetType())
		{
		case ImageHandle::ImageType::Internal:
		{
			TextureResourceAllocationInfo const* imageResource = GetImageResource(imageHandle);
			CA_ASSERT_BREAK(imageResource != nullptr, "Invalid Internal Image Handle: {}", imageHandle.GetName());
			return imageResource->gpuResource.GetResource();
		}
		case ImageHandle::ImageType::External:
		{
			auto* imageObject = imageHandle.GetTexturePtr<D3DImageObject>();
			if (imageObject == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Image Handle: {}", imageHandle.GetName());
				return nullptr;
			}
			return imageObject->GetGPUResource().GetResource();
		}
		case ImageHandle::ImageType::Backbuffer:
		{
			auto* windowContext = imageHandle.GetWindowPtr<WindowContext>();
			if (windowContext == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Backbuffer Handle: {}", imageHandle.GetName());
				return nullptr;
			}
			return windowContext->GetCurrentBackBufferResource().Get();
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Image Handle Type: {}", (int)imageHandle.GetType());
			return nullptr;
		}
	}

	ID3D12Resource* D3D12GraphLocalResourceManager::GetBufferD3D12Resource(BufferHandle const& bufferHandle) const
	{
		switch (bufferHandle.GetType())
		{
		case BufferHandle::BufferType::Internal:
		{
			BufferResourceAllocationInfo const* bufferResource = GetBufferResource(bufferHandle);
			if (bufferResource == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Internal Buffer Handle: {}", bufferHandle.GetName());
				return nullptr;
			}
			return bufferResource->gpuResource.GetResource();
		}
		case BufferHandle::BufferType::External:
		{
			auto* bufferObject = bufferHandle.GetBufferPtr<D3DBufferObject>();
			if (bufferObject == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Buffer Handle: {}", bufferHandle.GetName());
				return nullptr;
			}
			return bufferObject->GetGPUResource().GetResource();
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Buffer Handle Type: {}", (int)bufferHandle.GetType());
			return nullptr;
		}
	}

	TextureResourceInfo D3D12GraphLocalResourceManager::GetTextureResourceInfo(ImageHandle const& imageHandle) const
	{
		switch (imageHandle.GetType())
		{
		case ImageHandle::ImageType::Internal:
		{
			TextureResourceAllocationInfo const* imageResource = GetImageResource(imageHandle);
			CA_ASSERT_BREAK(imageResource != nullptr, "Invalid Internal Image Handle: {}", imageHandle.GetName());
			return TextureResourceInfo{ imageResource->gpuResource.GetResource(), imageResource->resourceDesc };
		}
		case ImageHandle::ImageType::External:
		{
			auto* imageObject = imageHandle.GetTexturePtr<D3DImageObject>();
			if (imageObject == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Image Handle: {}", imageHandle.GetName());
				return {};
			}
			return { imageObject->GetGPUResource().GetResource(), imageObject->GetDescriptor() };
		}
		case ImageHandle::ImageType::Backbuffer:
		{
			auto* windowContext = imageHandle.GetWindowPtr<WindowContext>();
			if (windowContext == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Backbuffer Handle: {}", imageHandle.GetName());
				return {};
			}
			return { windowContext->GetCurrentBackBufferResource().Get(), windowContext->GetBackbufferDescriptor()};
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Image Handle Type: {}", (int)imageHandle.GetType());
			return {};
		}
	}

	BufferResourceInfo D3D12GraphLocalResourceManager::GetBufferResourceInfo(BufferHandle const& bufferHandle) const
	{
		switch (bufferHandle.GetType())
		{
		case BufferHandle::BufferType::Internal:
		{
			BufferResourceAllocationInfo const* bufferResource = GetBufferResource(bufferHandle);
			if (bufferResource == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Internal Buffer Handle: {}", bufferHandle.GetName());
				return {};
			}
			return { bufferResource->gpuResource.GetResource(), bufferResource->resourceDesc };
		}
		case BufferHandle::BufferType::External:
		{
			auto* bufferObject = bufferHandle.GetBufferPtr<D3DBufferObject>();
			if (bufferObject == nullptr)
			{
				CA_LOG_ERR_BREAK("Invalid Buffer Handle: {}", bufferHandle.GetName());
				return {};
			}
			return { bufferObject->GetGPUResource().GetResource(), bufferObject->GetDescriptor() };
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Buffer Handle Type: {}", (int)bufferHandle.GetType());
			return {};
		}
	}


	TextureResourceAllocationInfo const* D3D12GraphLocalResourceManager::GetImageResource(ImageHandle const& imageHandle) const
	{
		auto found = imageHandleToResource.find(imageHandle);
		if (found == imageHandleToResource.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	TextureResourceAllocationInfo* D3D12GraphLocalResourceManager::GetImageResource(ImageHandle const& imageHandle)
	{
		auto found = imageHandleToResource.find(imageHandle);
		if (found == imageHandleToResource.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	BufferResourceAllocationInfo* D3D12GraphLocalResourceManager::GetBufferResource(BufferHandle const& bufferHandle)
	{
		auto found = bufferHandleToResource.find(bufferHandle);
		if (found == bufferHandleToResource.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	BufferResourceAllocationInfo const* D3D12GraphLocalResourceManager::GetBufferResource(BufferHandle const& bufferHandle) const
	{
		auto found = bufferHandleToResource.find(bufferHandle);
		if (found == bufferHandleToResource.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	DescriptorAllocation TextureResourceAllocationInfo::EnsureResourceView(EResourceViewType viewType
		, RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet, GPUTextureView const& textureView)
	{
		switch (viewType)
		{
		case EResourceViewType::eSRV:
			return textureResourceViews.EnsureSRV_NoLock(app, allocatorSet, pResource, resourceDesc, textureView);
		case EResourceViewType::eUAV:
			return textureResourceViews.EnsureUAV_NoLock(app, allocatorSet, pResource, resourceDesc, textureView);
		case EResourceViewType::eRTV:
			return textureResourceViews.EnsureRTV_NoLock(app, allocatorSet, pResource, resourceDesc, textureView);
		case EResourceViewType::eDSV:
			return textureResourceViews.EnsureDSV_NoLock(app, allocatorSet, pResource, resourceDesc, textureView);
		default:
			throw std::invalid_argument("Invalid internal texture view " + std::to_string(int(viewType)));
		}
	}

	void WriteBufferDescriptor(EResourceViewType viewType, ID3D12Device* device, ID3D12Resource* resource,
		GPUBufferDescriptor const& descriptor, BufferRange range, D3D12_CPU_DESCRIPTOR_HANDLE destination)
	{
		if (!resource || !range.Resolve(resource->GetDesc().Width, 0, CheckedBufferBytes(descriptor)))
			throw std::invalid_argument("Invalid D3D12 buffer view extent");
		switch (viewType)
		{
		case EResourceViewType::eSRV:
		{
			auto desc = GetSRVDescFromGPUBufferDescriptor(descriptor, range);
			device->CreateShaderResourceView(resource, &desc, destination);
			GS_EVENT("pool_srv res=%llu first=%llu count=%u stride=%u handle=%llu", gs_trace::id(resource),
				desc.Buffer.FirstElement, desc.Buffer.NumElements, desc.Buffer.StructureByteStride, gs_trace::id(destination.ptr));
			return;
		}
		case EResourceViewType::eUAV:
		{
			auto desc = GetUAVDescFromGPUBufferDescriptor(descriptor, range);
			device->CreateUnorderedAccessView(resource, nullptr, &desc, destination);
			IV_EVENT("pool_uav res=%llu first=%llu count=%u stride=%u handle=%llu", gs_trace::id(resource),
				desc.Buffer.FirstElement, desc.Buffer.NumElements, desc.Buffer.StructureByteStride, gs_trace::id(destination.ptr));
			return;
		}
		case EResourceViewType::eCBV:
		{
			if (range.base || range.length > UINT32_MAX - 255)
				throw std::invalid_argument("Invalid dedicated constant buffer range");
			auto desc = GetCBVDescFromGPUBufferDescriptor(resource->GetGPUVirtualAddress(), static_cast<UINT>(range.length));
			device->CreateConstantBufferView(&desc, destination);
			return;
		}
		default:
			throw std::invalid_argument("Incompatible buffer view " + std::to_string(int(viewType)));
		}
	}

	DescriptorAllocation const& BufferResourceViews::EnsureResourceView_NoLock(EResourceViewType viewType
		, RenderBackend_D3D12* app
		, ID3D12Resource* pResource
		, CPUDescriptorAllocatorSet& allocatorSet
		, GPUBufferDescriptor const& resourceDesc, BufferRange range)
	{
		auto& view = Slot(viewType);
		if (!view.IsValid())
		{
			view = allocatorSet.m_SRV_UAV_CBV_Allocator.AllocDescriptors(1);
			WriteBufferDescriptor(viewType, app->GetDevice().Get(), pResource, resourceDesc,
				range, view.CPUHandle());
		}
		return view;
	}

	DescriptorAllocation& BufferResourceViews::Slot(EResourceViewType viewType)
	{
		switch (viewType)
		{
		case EResourceViewType::eSRV: return srv;
		case EResourceViewType::eUAV: return uav;
		case EResourceViewType::eCBV: return cbv;
		default: throw std::invalid_argument("Incompatible buffer view " + std::to_string(int(viewType)));
		}
	}

	DescriptorAllocation BufferResourceAllocationInfo::EnsureResourceView(EResourceViewType viewType
		, RenderBackend_D3D12* app
		, CPUDescriptorAllocatorSet& allocatorSet)
	{
		if (storage == GraphBufferStorage::Slice && viewType != EResourceViewType::eSRV)
			throw std::invalid_argument("Writable or constant view of a D3D12 graph buffer slice");
		return bufferResourceView.EnsureResourceView_NoLock(viewType, app, pResource, allocatorSet, resourceDesc,
			storage == GraphBufferStorage::Slice ? range : BufferRange::Whole(CheckedBufferBytes(resourceDesc)));
	}

}
