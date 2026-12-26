	namespace upload_page_ranges_test
	{
		constexpr size_t PageBytes = 65'536;
		constexpr size_t PageLimit = 32;
		constexpr uint8_t Sentinel = 0xD7;
		constexpr uint64_t WaitNs = 10'000'000'000ull;

		void Require(bool passed, std::string const& detail)
		{
			if (!passed) throw std::runtime_error("[upload-ranges] " + detail);
		}

		std::vector<uint8_t> Pattern(size_t size, uint32_t seed)
		{
			// Patterns distinguish adjacent source slices and every expected write from the sentinel.
			std::vector<uint8_t> bytes(size);
			for (auto& byte : bytes)
			{
				seed = seed * 1664525u + 1013904223u;
				byte = static_cast<uint8_t>(seed >> 24);
				if (byte == Sentinel) byte = 0x39;
			}
			return bytes;
		}

		struct Target
		{
			BufferHandle buffer;
			std::vector<uint8_t> bytes;

			Target(CRenderBackend& backend, size_t size) : bytes(size, Sentinel)
			{
				auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(size, 1),
					EBufferUsage::eDataDst | EBufferUsage::eDataSrc);
				Require(bool(resource), "could not create upload destination");
				buffer = BufferHandle(resource);
			}
		};

		struct Writes
		{
			castl::shared_ptr<GPUGraph> graph = castl::make_shared<GPUGraph>();
			std::vector<std::vector<uint8_t>> borrowed;

			void Add(Target& target, size_t offset, size_t size, uint32_t seed, bool copy)
			{
				auto bytes = Pattern(size, seed);
				std::copy(bytes.begin(), bytes.end(), target.bytes.begin() + offset);
				if (copy)
				{
					graph->ScheduleData(target.buffer, bytes.data(), bytes.size(), offset, true);
					std::fill(bytes.begin(), bytes.end(), Sentinel);
				}
				else
				{
					auto const& stored = borrowed.emplace_back(std::move(bytes));
					graph->ScheduleData(target.buffer, stored.data(), stored.size(), offset, false);
				}
			}

			void ReleaseSources()
			{
				graph.reset();
				for (auto& bytes : borrowed) std::fill(bytes.begin(), bytes.end(), Sentinel);
				borrowed.clear();
			}
		};

		struct ExpectedCycle
		{
			uint64_t requests, payload, occupied, pages, temporaryRequested = 0;
		};

		struct Observation
		{
			gpu_memory::Context context;
			uint64_t allocationBytes = 0;
		};

		class Test
		{
			CRenderBackend& backend;
			TaskScheduler* scheduler;

			gpu_memory::Snapshot Sample(std::string const& phase)
			{
				auto snapshot = QueryGPUMemory(backend, gpu_memory::Mode::Summary, phase);
				Require(snapshot.status == gpu_memory::Status::Ready && snapshot.backend == "d3d12",
					phase + " memory snapshot unavailable: " + snapshot.reason);
				return snapshot;
			}

			static gpu_memory::Context const& FindSlot(gpu_memory::Snapshot const& snapshot, uint64_t slot)
			{
				auto const found = std::find_if(snapshot.contexts.begin(), snapshot.contexts.end(),
					[&](auto const& context) { return context.slot == slot; });
				Require(found != snapshot.contexts.end(), "snapshot missing slot " + std::to_string(slot));
				return *found;
			}

			static uint64_t CheckAllocation(gpu_memory::Snapshot const& snapshot, gpu_memory::Context const& context,
				uint64_t temporaryAllocations, std::string const& label)
			{
				uint64_t allocations = 0, bytes = 0;
				auto const allocator = "slot-" + std::to_string(context.slot);
				for (auto const& domain : snapshot.domains)
				{
					if (domain.allocator != allocator) continue;
					allocations += domain.allocations;
					bytes += domain.allocated;
				}
				Require(allocations == context.pages + temporaryAllocations &&
					bytes == context.capacity + context.temporaryBytes, label + " slot allocator footprint mismatch");
				return bytes;
			}

			GraphSubmissionResult Submit(Writes& writes, std::string const& label)
			{
				auto result = ExecuteGraphDeferred(backend, scheduler, writes.graph);
				writes.ReleaseSources();
				Require(result.status == GraphStatus::Success && result.error == GraphError::None && result.deferred &&
					result.submissions > 0 && result.submittedMask == result.signaledMask &&
					result.points.Value(EGPUQueueType::eDirect) > 0 && !result.presentAttempts,
					label + " failed to submit (status=" + std::to_string(int(result.status)) +
					" error=" + std::to_string(int(result.error)) + ")");
				return result;
			}

			void Complete(GraphSubmissionResult const& result, std::string const& label)
			{
				Require(WaitGraphPoints(backend, result.points, WaitNs) == GPUWaitStatus::Complete,
					label + " graph completion failed");
			}

		public:
			bool const measure;

			Test(CRenderBackend& backend, TaskScheduler* scheduler) : backend(backend), scheduler(scheduler),
				measure([] { auto flag = std::getenv("CASCADED_GPU_MEMORY_STATS"); return flag && std::string_view(flag) == "1"; }()) {}

			template<class Handle>
			std::vector<uint8_t> Read(Handle const& handle, std::vector<uint8_t> actual, std::string const& label)
			{
				auto token = backend.Readback(handle, actual);
				Require(bool(token), label + " readback rejected");
				token->Wait();
				Require(token->IsReady(), label + " readback did not complete");
				return actual;
			}

			template<class Handle>
			void CheckBytes(Handle const& handle, std::vector<uint8_t> const& expected, std::string const& label)
			{
				std::vector<uint8_t> poison(expected.size());
				std::transform(expected.begin(), expected.end(), poison.begin(), [](uint8_t byte) { return uint8_t(byte ^ 0xFF); });
				auto const actual = Read(handle, std::move(poison), label);
				auto const mismatch = std::mismatch(expected.begin(), expected.end(), actual.begin());
				if (mismatch.first != expected.end())
					throw std::runtime_error("[upload-ranges] " + label + " byte " +
						std::to_string(mismatch.first - expected.begin()) + " expected " + std::to_string(*mismatch.first) +
						" got " + std::to_string(*mismatch.second));
			}

			void Initialize(std::initializer_list<Target const*> targets, std::string const& label)
			{
				Writes writes;
				for (auto const* target : targets)
					writes.graph->ScheduleData(target->buffer, target->bytes);
				Complete(Submit(writes, label + " sentinel initialization"), label + " sentinel initialization");
				for (auto const* target : targets) CheckBytes(target->buffer, target->bytes, label + " sentinel readback");
			}

			Observation Run(Writes& writes, ExpectedCycle expected, std::string const& label)
			{
				gpu_memory::Snapshot before;
				if (measure) before = Sample(label + ".before");
				auto const result = Submit(writes, label);
				if (!measure)
				{
					Complete(result, label);
					return {};
				}

				auto const submitted = Sample(label + ".submitted");
				Observation observed;
				for (auto const& candidate : submitted.contexts)
				{
					auto const& previous = FindSlot(before, candidate.slot);
					if (candidate.current.sequence == previous.current.sequence) continue;
					Require(observed.context.slot == 0 && candidate.current.sequence > previous.current.sequence,
						label + " ambiguous upload slot");
					observed.context = candidate;
				}
				auto const& context = observed.context;
				auto const& cycle = context.current;
				Require(context.slot != 0, label + " missing new upload cycle");
				std::cout << "[upload-ranges] " << label << " slot=" << context.slot << " sequence=" << cycle.sequence
					<< " requests=" << cycle.requests << " payload=" << cycle.payload << " occupied=" << cycle.occupied
					<< " pages=" << cycle.pagesUsed << " createdPages=" << cycle.createdPages << " reusedPages=" << cycle.reusedPages
					<< " cachedPages=" << context.pages << " temporaryRequests=" << cycle.temporaryRequests
					<< " temporaryRequested=" << cycle.temporaryRequested << " temporaryBytes=" << cycle.temporaryBytes << std::endl;
				Require(cycle.requests == expected.requests && cycle.payload == expected.payload && cycle.occupied == expected.occupied &&
					cycle.pagesUsed == expected.pages && cycle.createdPages + cycle.reusedPages == expected.pages &&
					cycle.temporaryRequests == uint64_t(expected.temporaryRequested != 0) && cycle.temporaryRequested == expected.temporaryRequested &&
					(expected.temporaryRequested ? cycle.temporaryBytes >= expected.temporaryRequested : cycle.temporaryBytes == 0),
					label + " unexpected upload cycle accounting");
				auto const& prior = FindSlot(before, context.slot);
				Require(context.pages == prior.pages + cycle.createdPages && context.pages >= expected.pages &&
					context.pages <= PageLimit && context.capacity == context.pages * PageBytes &&
					context.temporaryBytes == cycle.temporaryBytes, label + " slot retention mismatch");
				// Exhaustion and oversize each have one dedicated overflow write.
				// Don't infer physical allocations from the number of logical ranges.
				auto const temporaryAllocations = uint64_t(expected.temporaryRequested != 0);
				observed.allocationBytes = CheckAllocation(submitted, context, temporaryAllocations, label);

				Complete(result, label);
				auto const completed = Sample(label + ".completed");
				auto const& retained = FindSlot(completed, context.slot);
				Require(retained.state == "completed" && retained.current.sequence == cycle.sequence &&
					retained.pages == context.pages && retained.temporaryBytes == context.temporaryBytes &&
					CheckAllocation(completed, retained, temporaryAllocations, label) == observed.allocationBytes,
					label + " upload allocations changed before the completed slot was reacquired");
				return observed;
			}
		};
	}

	void TestUploadPageRanges(TestContext& ctx)
	{
		using namespace upload_page_ranges_test;
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		Test test(backend, scheduler.get());
		size_t verified = 0;
		auto check = [&](Target const& target, std::string const& label) {
			test.CheckBytes(target.buffer, target.bytes, label);
			verified += target.bytes.size();
		};

		{
			Target a(backend, PageBytes + 100), b(backend, 256);
			test.Initialize({&a, &b}, "boundary");
			Writes writes;
			// Source offsets 0, 7, 20, and 65535 share one page; the next write starts page two.
			writes.Add(a, 19, 7, 11, true);
			writes.Add(b, 63, 13, 12, false);
			writes.Add(a, 40, PageBytes - 21, 13, false);
			writes.Add(b, 109, 1, 14, true);
			writes.Add(b, 3, 11, 15, false);
			test.Run(writes, {5, PageBytes + 11, PageBytes + 11, 2}, "boundary");
			check(a, "boundary buffer A");
			check(b, "boundary buffer B");
		}

		{
			Target target(backend, PageLimit * PageBytes + 64);
			test.Initialize({&target}, "exhaustion");
			Writes writes;
			for (size_t i = 0; i < PageLimit; ++i)
				writes.Add(target, 13 + i * PageBytes, PageBytes, 100 + static_cast<uint32_t>(i), i % 2 == 0);
			writes.Add(target, PageLimit * PageBytes + 29, 19, 53, false);
			auto const filled = test.Run(writes, {PageLimit + 1, PageLimit * PageBytes + 19, PageLimit * PageBytes, PageLimit, 19},
				"exhaustion");
			check(target, "exhaustion buffer");
			// Keep the same four deferred submissions and full readback with diagnostics off.
			{
				bool reacquired = false;
				for (size_t i = 0; i < 4; ++i)
				{
					Writes reuse;
					reuse.Add(target, 5, 3, 200 + static_cast<uint32_t>(i), false);
					auto const observed = test.Run(reuse, {1, 3, 3, 1}, "reuse." + std::to_string(i));
					auto const& context = observed.context;
					if (!test.measure || context.slot != filled.context.slot) continue;
					auto const& old = context.previous;
					auto const& filledCycle = filled.context.current;
					Require(old.sequence == filledCycle.sequence && old.requests == filledCycle.requests &&
						old.payload == filledCycle.payload && old.occupied == filledCycle.occupied && old.pagesUsed == PageLimit &&
						old.temporaryRequests == 1 && old.temporaryRequested == 19 && old.temporaryBytes == filled.context.temporaryBytes &&
						context.pages == PageLimit && context.current.reusedPages == 1 &&
						observed.allocationBytes + old.temporaryBytes == filled.allocationBytes,
						"reacquired exhaustion slot did not retain pages and release its temporary allocation");
					reacquired = true;
				}
				Require(!test.measure || reacquired, "exhaustion slot was never reacquired");
				check(target, "reacquired exhaustion buffer");
			}
		}

		{
			Target target(backend, PageBytes + 54);
			test.Initialize({&target}, "oversize");
			Writes writes;
			writes.Add(target, 17, PageBytes + 1, 91, true);
			test.Run(writes, {1, PageBytes + 1, 0, 0, PageBytes + 1}, "oversize");
			check(target, "oversize buffer");
		}

		{
			constexpr uint32_t width = 11, height = 7;
			constexpr auto format = ETextureFormat::E_R8G8B8A8_UNORM;
			Target target(backend, 117);
			test.Initialize({&target}, "mixed");
			auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(width, height, format),
				ETextureAccessType::eTransferDst | ETextureAccessType::eTransferSrc);
			auto output = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(12, sizeof(float)),
				EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc);
			auto params = backend.CreateShaderStruct(CANAME("TestComputeBufferParams"));
			Require(texture && output && params && params->Parameters() && params->Parameters()->Layout(),
				"missing mixed texture, compute output, or parameter layout");
			ImageHandle const image(texture);
			BufferHandle const outputBuffer(output);
			constexpr float time = 0.75f;
			params->SetBuffer(CANAME("RWVertexBuffer"), outputBuffer).SetValue(CANAME("time"), time);
			auto const constantBytes = params->Parameters()->Layout().Root().size;
			Require(constantBytes >= sizeof(time) && constantBytes <= PageBytes, "invalid mixed constant size");
			auto const texels = Pattern(GetImageByteSize(width, height, format), 77);

			Writes writes;
			writes.graph->ScheduleData(image, texels);
			writes.Add(target, 41, 11, 81, false);
			writes.graph->Comp(ComputeBatch::New(true)
				.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
					.SetParam(CANAME("computeParams"), params)));
			writes.Add(target, 7, 23, 82, true);
			auto const rangedBytes = constantBytes + 11 + 23;
			auto const rangedPages = (rangedBytes + PageBytes - 1) / PageBytes;
			test.Run(writes, {4, texels.size() + rangedBytes, PageBytes + rangedBytes, 1 + rangedPages}, "mixed");
			check(target, "mixed buffer");
			test.CheckBytes(image, texels, "mixed texture");
			verified += texels.size();

			std::array<float, 12> values{};
			auto const result = test.Read(outputBuffer, std::vector<uint8_t>(sizeof(values), 0xFF), "mixed constants");
			std::memcpy(values.data(), result.data(), sizeof(values));
			constexpr std::array<float, 4> x{-0.5f, 0.5f, 0.5f, -0.5f};
			constexpr std::array<float, 4> y{-0.5f, -0.5f, 0.5f, 0.5f};
			for (size_t i = 0; i < x.size(); ++i)
			{
				auto const expectedY = y[i] + 0.2f * std::sin(time + static_cast<float>(i));
				Require(values[3 * i] == x[i] && std::abs(values[3 * i + 1] - expectedY) <= 1e-5f && values[3 * i + 2] == 0.5f,
					"mixed constant-driven compute output mismatch at vertex " + std::to_string(i));
			}
			verified += result.size();
		}

		std::cout << "[upload-ranges] PASS verifiedBytes=" << verified << " pageBytes=" << PageBytes
			<< " pageLimit=" << PageLimit << " stats=" << (test.measure ? "checked" : "disabled") << std::endl;
	}
