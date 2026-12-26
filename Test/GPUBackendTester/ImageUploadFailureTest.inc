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
	auto largeImage = image(4096, 4097);
	std::vector<uint8_t> large(GetImageByteSize(4096, 4097, format), 88), pattern(large.size());
	for (size_t i = 0; i < pattern.size(); ++i)
		pattern[i] = static_cast<uint8_t>((i * 13) ^ (i >> 8) ^ (i / (4096 * 4)) ^ 0xa5);
	auto submit = [&](auto graph, char const* stage, bool valid) {
		auto const& passes = graph->GetDataTransfers();
		if (passes.size() != 1 || passes.front().m_BufferDataUploads.empty() || passes.front().m_ImageDataUploads.empty())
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
			throw std::runtime_error("failed mixed upload was not rejected atomically");
	};
	auto verify = [&] {
		check(buffer, bytes);
		check(smallImage, pixels);
		check(largeImage, large);
		std::cout << "[image-upload] verified buffer=" << bytes.size() << " small=" << pixels.size()
			<< " large=" << large.size() << std::endl;
	};
	auto mixed = [&](auto const& values, auto const& smallPixels, auto const& big) {
		auto graph = backend.CreateRecordingGraph();
		graph->ScheduleData(buffer, values.data(), values.size(), 0, false)
			.ScheduleData(smallImage, smallPixels.data(), smallPixels.size(), 0, false)
			.ScheduleData(largeImage, big.data(), big.size(), 0, false);
		return graph;
	};
	std::fill(bytes.begin(), bytes.end(), 19);
	for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<uint8_t>(19 + 13 * i);
	submit(mixed(bytes, pixels, large), "initial", true);
	verify();
	std::vector<uint8_t> changed(bytes.size(), 127), smallPattern(pixels.size(), 33);
	auto original = backend.CreateRecordingGraph();
	original->ScheduleData(buffer, changed.data(), changed.size(), 0, false)
		.ScheduleData(largeImage, large.data(), large.size(), 0, false);
	submit(original, "oversized", true);
	bytes.swap(changed);
	verify();
	submit(mixed(changed, smallPattern, pattern), "pattern", true);
	bytes.swap(changed);
	pixels.swap(smallPattern);
	large.swap(pattern);
	verify();

	auto const faultText = EnvTextA("CA_VSTAGE_IMAGE_FAULT");
	if (!faultText.empty())
	{
		auto action = std::stoul(faultText);
		auto module = GetModuleHandleA("VulkanRenderBackend.dll");
		auto arm = reinterpret_cast<bool(*)(unsigned)>(GetProcAddress(module, "TestVulkanStagingFault"));
		auto graph = backend.CreateRecordingGraph();
		graph->ScheduleData(buffer, changed.data(), changed.size(), 0, false);
		// Exercise normal page growth before reaching the oversized allocation.
		if (action <= 2)
			for (size_t i = 0; i < 96; ++i)
				graph->ScheduleData(smallImage, smallPattern.data(), smallPattern.size(), 0, false);
		graph->ScheduleData(largeImage, pattern.data(), pattern.size(), 0, false);
		if (action > 6 || !action || !arm || !arm(unsigned(action))) throw std::runtime_error("staging fault setup");
		submit(graph, "injected", false);
		if (!arm(0)) throw std::runtime_error("staging fault missed");
		std::cout << "[image-upload] fault=" << action << " hit=1" << std::endl;
		verify();
	}
	for (std::string_view invalid : {"null", "short", "offset", "overflow"})
	{
		auto graph = mixed(changed, smallPattern, pattern);
		if (invalid == "overflow")
			graph->ScheduleData(buffer, changed.data(), 4, UINT64_MAX - 2, false);
		else
			graph->ScheduleData(smallImage, invalid == "null" ? nullptr : smallPattern.data(),
				smallPattern.size() - (invalid == "short"), invalid == "offset" ? 4 : 0, false);
		submit(graph, invalid.data(), false);
		verify();
	}
	std::fill(changed.begin(), changed.end(), 239);
	for (size_t i = 0; i < smallPattern.size(); ++i) smallPattern[i] = static_cast<uint8_t>(239 + 13 * i);
	submit(mixed(changed, smallPattern, pattern), "retry", true);
	bytes.swap(changed);
	pixels.swap(smallPattern);
	large.swap(pattern);
	verify();
	std::cout << "[image-upload] PASS full buffer and image readbacks" << std::endl;
}
