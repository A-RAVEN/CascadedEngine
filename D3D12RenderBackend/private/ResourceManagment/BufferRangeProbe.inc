// Probe-only checks share the actual allocation and descriptor arithmetic.
static bool CheckBufferRanges()
{
	using namespace graphics_backend;
	BufferRange const range{ 80, 80, 96 };
	auto const srv = GetSRVDescFromGPUBufferDescriptor({1, 80}, range);
	auto rejects = [](auto operation) {
		try { operation(); }
		catch (std::invalid_argument const&) { return true; }
		return false;
	};
	auto const bounds = range.Resolve(256, 12, 4) == 92 && range.Resolve(256, 76, 4) == 156
		&& range.Resolve(256, 0, 80) == 80 && !range.Resolve(256, 79, 2) && !range.Resolve(256, 0, 0)
		&& !range.Resolve(256, UINT64_MAX - 1, 4) && !range.Resolve(175, 0, 1)
		&& !BufferRange{UINT64_MAX - 4, 8, 8}.Resolve(UINT64_MAX, 0, 1)
		&& !BufferRange{80, 80, 64}.Resolve(256, 0, 1);
	auto const product = rejects([] { CheckedBufferBytes({UINT64_MAX / 2 + 2, 2}); });
	auto const large = 1ull << 32;
	auto const descriptors = srv.Buffer.FirstElement == 1 && srv.Buffer.NumElements == 1
		&& srv.Buffer.StructureByteStride == 80
		&& GetSRVDescFromGPUBufferDescriptor({1,4}, {large * 4, 4, 4}).Buffer.FirstElement == large
		&& rejects([&] { GetSRVDescFromGPUBufferDescriptor({1,0}, range); })
		&& rejects([] { GetSRVDescFromGPUBufferDescriptor({1,80}, {81,80,80}); })
		&& rejects([&] { GetSRVDescFromGPUBufferDescriptor({large,4}, BufferRange::Whole(large * 4)); })
		&& rejects([&] { GetSRVDescFromGPUBufferDescriptor({1,large}, BufferRange::Whole(large)); });
	GS_EVENT("buffer_ranges bounds=%u product=%u descriptors=%u", unsigned(bounds), unsigned(product), unsigned(descriptors));
	return bounds && product && descriptors;
}
