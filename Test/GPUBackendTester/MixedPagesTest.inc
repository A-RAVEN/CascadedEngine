// Included inside pooled_buffer_test. Capture the caller's intent before
// allocation, independently of backend eligibility and physical placement.
void RunMixed(Fixture const& fixture)
{
	auto& backend = fixture.backend;
	fixture.Sample("baseline");
	auto announce = [](std::string const& name, uint64_t count, uint64_t stride, EBufferUsageFlags usage) {
		std::cout << "[gs-pool] intent=" << name << " count=" << count << " stride=" << stride
			<< " usage=" << static_cast<EBufferUsageFlags::MaskType>(usage) << std::endl;
	};
	auto create = [&](std::string const& label, uint64_t count, uint64_t stride, EBufferUsageFlags usage = inputUsage) {
		announce(label, count, stride, usage);
		auto buffer = backend.CreateGPUBuffer({count, stride}, usage);
		Object(label, buffer, count, stride, usage);
		return buffer;
	};
	auto verify = [&](char const* name, Buffer const& buffer, std::vector<uint32_t> const& expected) {
		std::vector<uint32_t> actual(expected.size());
		auto token = backend.Readback(BufferHandle(buffer),
			{reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)});
		Require(bool(token), "mixed readback rejected");
		token->Wait();
		Require(token->IsReady() && expected == actual, std::string(name) + " readback mismatch");
		std::cout << "[gs-pool] readback=" << name;
		for (auto value : actual) std::cout << ' ' << value;
		std::cout << std::endl;
	};
	{
		auto upload = backend.CreateRecordingGraph();
		auto block = backend.CreateShaderStruct(CANAME("MixedPageParams"));
		Require(bool(block), "reflection missing for mixed page");
		std::vector<Buffer> inputs;
		std::vector<std::string> names;
		std::vector<std::vector<uint32_t>> values;
		auto words = [&](std::string const& name, uint64_t count, uint64_t stride) {
			names.push_back(name);
			auto& data = values.emplace_back(count * stride / 4);
			for (size_t i = 0; i < data.size(); ++i) data[i] = uint32_t(10000 * values.size() + i);
			return data;
		};
		auto raw = [&](std::string const& name, uint64_t count, uint64_t stride) {
			auto buffer = create(name, count, stride);
			inputs.push_back(buffer);
			auto data = words(name, count, stride);
			upload->ScheduleData(BufferHandle(buffer), data.data(), data.size() * sizeof(uint32_t));
		};
		raw("neighbor5", 1, 40);
		raw("neighbor3", 2, 24);
		raw("neighbor1", 1, 64);
		raw("raw80", 2, 80);
		raw("equal", 4, 40);
		std::vector<uint32_t> expected;
		auto typed = [&]<size_t width>(char const* name, uint64_t count) {
			using Row = std::array<uint32_t, width>;
			announce(name, count, sizeof(Row), inputUsage);
			auto target = ShaderBuffer<Row>::Create(backend, block, name, count,
				[](std::span<Row const> records, std::span<unsigned char> bytes) {
					Require(records.size_bytes() == bytes.size(), "mixed typed extent");
					std::memcpy(bytes.data(), records.data(), bytes.size());
				});
			auto buffer = target.Resource();
			Object(name, buffer, count, sizeof(Row), inputUsage);
			inputs.push_back(buffer);
			auto data = words(name, count, sizeof(Row));
			std::vector<Row> rows(count);
			std::memcpy(rows.data(), data.data(), data.size() * sizeof(uint32_t));
			upload->ScheduleData(target, std::span<Row const>(rows));
			block->SetBuffer(name, BufferHandle(buffer));
			expected.push_back(data.front());
			expected.push_back(data.back());
		};
		typed.operator()<10>("a40", 3);
		typed.operator()<20>("a80", 2);
		typed.operator()<12>("a48", 3);
		typed.operator()<16>("a64", 1);
		typed.operator()<16>("b64", 3);
		auto output = create("result", expected.size(), 4, outputUsage);
		block->SetBuffer(CANAME("target"), BufferHandle(output));
		uint64_t odd = 7 + 2 * (uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) % 24);
		raw("vary1", 3 + odd % 5, 8 * odd);
		raw("vary2", 4 + odd % 3, 4 * odd);
		raw("vary3", 2, 16 * odd);
		fixture.Sample("mixed-held");
		fixture.Done("upload", fixture.Submit("upload", std::move(upload)));
		auto patch = backend.CreateRecordingGraph();
		auto const changed = inputs.at(6);
		values.at(6).back() = expected.at(3) = 912345;
		patch->ScheduleData(BufferHandle(changed), &expected.at(3), sizeof(uint32_t), values.at(6).size() * 4 - 4);
		fixture.Done("patch", fixture.Submit("patch", std::move(patch)));
		auto bad = backend.CreateRecordingGraph();
		bad->ScheduleData(BufferHandle(changed), &expected.at(3), sizeof(uint32_t), values.at(6).size() * 4 - 1);
		fixture.Submit("bounds", std::move(bad), GraphError::Recording);
		auto graph = backend.CreateRecordingGraph();
		fixture.Dispatch(*graph, false, CAPATH("Shaders/Test/TestMixedPages"), "readMixedPages", CANAME("mixed"), block);
		auto execution = fixture.Submit("consume", std::move(graph));
		fixture.Sample("mixed-submitted");
		fixture.Done("consume", execution);
		for (size_t i = 0; i < inputs.size(); ++i) verify(names[i].c_str(), inputs[i], values[i]);
		verify("result", output, expected);
	}
	backend.WaitIdle();
	fixture.Sample("mixed-cleared");
	{
		std::array<Buffer, 4> sections;
		for (size_t i = 0; i < sections.size(); ++i) sections[i] = create("quarter" + std::to_string(i), 4096, 4);
		auto next = create("second", 2048, 4);
		sections[2].reset();
		sections[0].reset();
		fixture.Sample("fragmented");
		auto fit = create("fit", 6144, 4);
		sections[1].reset();
		auto exact = create("exact", 8192, 4);
		auto above = create("above", 8193, 4);
		fixture.Sample("refilled");
	}
	auto reject = [&](char const* label, uint64_t count, uint64_t stride) {
		announce(label, count, stride, inputUsage);
		try { (void)backend.CreateGPUBuffer({count, stride}, inputUsage); }
		catch (std::invalid_argument const&) { return; }
		Require(false, "invalid buffer accepted");
	};
	reject("zero", 0, 4);
	reject("overflow", UINT64_MAX, 12);
	reject("invalidStride", 1, 2052);
	fixture.Sample("cleared");
}
