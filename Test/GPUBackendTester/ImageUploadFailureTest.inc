// Explicit Vulkan case. Expected error diagnostics are not part of the normal transfer suite.
void TestImageUploadFailure(TestContext& ctx)
{
	if (ctx.backendName != "vulkan") throw std::runtime_error("Vulkan backend required");
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	constexpr auto format = ETextureFormat::E_R8G8B8A8_UNORM;
	auto image = [&](uint32_t w, uint32_t h) {
		auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(w, h, format),
			ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
		if (!texture) throw std::runtime_error("could not create test texture");
		return ImageHandle(texture);
	};
	auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(16, 4),
		EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
	if (!resource) throw std::runtime_error("could not create test buffer");
	BufferHandle const buffer(resource);
	auto smallImage = image(16, 16);
	std::vector<uint8_t> bytes(64), pixels(GetImageByteSize(16, 16, format));
	auto check = [&](auto const& target, std::vector<uint8_t> const& expected) {
		std::vector<uint8_t> actual(expected.size(), 0xCC);
		auto token = backend.Readback(target, actual);
		if (!token) throw std::runtime_error("image upload check readback rejected");
		token->Wait();
		if (!token->IsReady() || actual != expected) throw std::runtime_error("image upload check data mismatch");
	};
	auto submit = [&](char const* stage, ImageHandle const& target, void const* source, uint64_t size,
		std::vector<uint8_t> const& values, bool valid) {
		auto graph = backend.CreateRecordingGraph();
		graph->ScheduleData(buffer, values).ScheduleData(target, source, size, 0, false);
		auto const& passes = graph->GetDataTransfers();
		if (passes.size() != 1 || passes[0].m_BufferDataUploads.size() != 1 || passes[0].m_ImageDataUploads.size() != 1)
			throw std::runtime_error("required mixed transfer missing");
		auto result = ExecuteGraphTracked(backend, scheduler.get(), graph);
		std::cout << "[image-upload] " << stage << " status=" << int(result.status) << " error=" << int(result.error)
			<< " submissions=" << result.submissions << " submitted=" << result.submittedMask
			<< " signaled=" << result.signaledMask << std::endl;
		if (valid)
		{
			if (result.status != GraphStatus::Success || result.error != GraphError::None || !result.submissions ||
				WaitGraphPoints(backend, result.points, 10'000'000'000ull) != GPUWaitStatus::Complete)
				throw std::runtime_error("valid mixed upload failed");
		}
		else if (result.status != GraphStatus::Failed || result.error != GraphError::Recording ||
			result.submissions || result.submittedMask || result.signaledMask || result.completedMask || !result.points.Empty())
			throw std::runtime_error("unrecorded image upload did not fail the entire mixed graph");
		check(buffer, bytes);
		check(smallImage, pixels);
	};
	auto success = [&](char const* stage, uint8_t seed) {
		std::fill(bytes.begin(), bytes.end(), seed);
		for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<uint8_t>(seed + 13 * i);
		submit(stage, smallImage, pixels.data(), pixels.size(), bytes, true);
	};
	success("initial", 19);
	std::vector<uint8_t> other(bytes.size(), 127);
	{
		auto largeImage = image(4096, 4097);
		std::vector<uint8_t> source(GetImageByteSize(4096, 4097, format), 88);
		submit("oversized", largeImage, source.data(), source.size(), other, false);
	}
	submit("null", smallImage, nullptr, pixels.size(), other, false);
	success("retry", 239);
	std::cout << "[image-upload] PASS full buffer and image readbacks" << std::endl;
}
