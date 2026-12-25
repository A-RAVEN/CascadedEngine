// Controlled locations cover placements that the production allocator must never create.
bool CheckPhysicalBufferCases()
{
	using namespace physical_buffer;
	using Access = ShaderCompilerSlang::EShaderResourceAccess;
	constexpr auto direct = EGPUQueueType::eDirect;
	constexpr auto compute = EGPUQueueType::eCompute;
	constexpr Location page{1, 7, 0, 65536};
	constexpr Location other{2, 7, 65536, 131072};
	constexpr Location overlap{3, 7, 32768, 98304};
	ResourceState read{Access::eReadOnly, EShaderTypeMask::eComp, EResourceUsage::eShaderResource, compute, false};
	ResourceState write{Access::eReadWrite, EShaderTypeMask::eComp, EResourceUsage::eShaderUnorderedAccess, compute, false};
	Command draw{{Stage::eRenderPass, 2, 3}};
	draw.bindings.push_back({{}, write, 0, 0, page});
	if (!draw.Validate(false)) return false;
	GPUResourceBindingInstance::BufferBindingElement array{};
	array.bindingInfo.descTableID = 1;
	array.bindings.resize(2);
	draw.Expand(array, read);
	if (draw.bindings.size() != 3 || draw.bindings[2].slot != 2 || draw.bindings[2].index != 1) return false;
	draw.bindings[1].location = other;
	if (!draw.Validate(false)) return false;
	draw.bindings[2].location = page;
	if (draw.Validate(false)) return false;
	draw.bindings.back().state = write;
	if (draw.Validate(false)) return false;
	draw.bindings.back().location = overlap;
	if (draw.Validate(false)) return false;
	draw.bindings.front().state = read;
	draw.bindings.back().location = page;
	draw.bindings.back().state = read;
	if (!draw.Validate(false) || Current(1, 2) || !Current(2, 2)) return false;

	GPUCompletionSet history;
	history.owner = 1;
	history.generation = 2;
	history.Add({direct, 105});
	history.Add({compute, 42});
	GPUExecutionBatch collapsed{};
	GPUCompletionSet single;
	single.Add({direct, 105});
	WaitForExternalAccess(collapsed, direct, single);
	if (collapsed.directWaitComputePoint || collapsed.computeWaitDirectPoint) return false;

	// Earlier compatible read needs only the writer. The later write also
	// covers the two previous readers, without stalling the unrelated prefix.
	GPUResourceAccess access;
	access.Publish(false, history);
	castl::vector<GPUExecutionBatch> batches(4);
	castl::vector<ExternalGraphAccess> tracked;
	ResourceUsageRangeData uses;
	uses.Expand(2, read);
	write.queueTypes = direct;
	uses.Expand(3, write);
	TrackExternalAccess(access, read, uses, batches, tracked);
	if (batches[1].directWaitComputePoint || batches[1].computeWaitDirectPoint ||
		batches[2].computeWaitDirectPoint || batches[3].directWaitComputePoint != 42 ||
		tracked.size() != 1 || !access.Dependencies(false).Empty()) return false;
	history.Add({direct, 107});
	PublishExternalAccess(tracked, history);
	auto const stored = access.Dependencies(true);
	if (stored.Value(direct) != 107 || stored.Value(compute)) return false;
	GS_EVENT("physical_cases ok=1");
	return true;
}
